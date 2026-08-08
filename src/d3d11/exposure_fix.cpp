#include "exposure_fix.h"

#include <windows.h>

#include <cstdlib>
#include <string>
#include <unordered_map>

#include "../common/config.h"
#include "../common/guard.h"
#include "../common/log.h"
#include "../common/vtable_hook.h"

namespace edvr {
namespace {

// ID3D11DeviceContext vtable indices.
//
// A frozen COM ABI: IUnknown occupies 0-2, ID3D11DeviceChild 3-6, and the
// ID3D11DeviceContext methods follow in d3d11.h declaration order. These are
// documented rather than guessed, and are still range-checked against the
// probed vtable before use.
constexpr size_t kSlotDispatch             = 41;
constexpr size_t kSlotCSSetUAVs            = 68;
constexpr size_t kSlotCSSetShader          = 69;
constexpr size_t kHighestSlotUsed          = 69;

typedef void(STDMETHODCALLTYPE* PFN_SetShader)(ID3D11DeviceContext*, void*,
                                               ID3D11ClassInstance* const*, UINT);
typedef void(STDMETHODCALLTYPE* PFN_Dispatch)(ID3D11DeviceContext*, UINT, UINT, UINT);
typedef void(STDMETHODCALLTYPE* PFN_CSSetUAVs)(ID3D11DeviceContext*, UINT, UINT,
                                               ID3D11UnorderedAccessView* const*,
                                               const UINT*);

struct State {
    VTableHook    hook;
    PFN_SetShader realCSSetShader = nullptr;
    PFN_Dispatch  realDispatch = nullptr;
    PFN_CSSetUAVs realCSSetUAVs = nullptr;

    // Shadow state, so a dispatch knows what was bound before it.
    void* curCS = nullptr;
    void* curUav[4] = {nullptr, nullptr, nullptr, nullptr};

    bool     enabled = false;
    uint64_t targetHash = 0;
    uint32_t copyMask = 0xF;
    bool     copyBtoA = false;

    uint32_t seenThisFrame = 0;
    ID3D11UnorderedAccessView* firstEye[4] = {nullptr, nullptr, nullptr, nullptr};
    uint64_t applied = 0;
    bool     rejected = false;

    std::unordered_map<void*, uint64_t> shaderHashes;
    CRITICAL_SECTION lock{};
    bool lockReady = false;
};

State* g_state = nullptr;
FaultBudget g_budget("exposureFix", 5);

uint64_t hashOf(void* shader) {
    if (!shader || !g_state || !g_state->lockReady) return 0;
    uint64_t out = 0;
    EnterCriticalSection(&g_state->lock);
    auto it = g_state->shaderHashes.find(shader);
    if (it != g_state->shaderHashes.end()) out = it->second;
    LeaveCriticalSection(&g_state->lock);
    return out;
}

// Two resources may only be copied if they are the same kind and size. The two
// eyes' equivalents always are; anything else means the configured shader hash
// no longer identifies what it did when it was verified, and the copy is
// skipped rather than applied to an unrelated resource.
bool copyCompatible(ID3D11Resource* a, ID3D11Resource* b) {
    if (!a || !b || a == b) return false;
    D3D11_RESOURCE_DIMENSION da = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    D3D11_RESOURCE_DIMENSION db = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    a->GetType(&da);
    b->GetType(&db);
    if (da != db) return false;

    if (da == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC x{}, y{};
        static_cast<ID3D11Buffer*>(a)->GetDesc(&x);
        static_cast<ID3D11Buffer*>(b)->GetDesc(&y);
        return x.ByteWidth == y.ByteWidth && x.StructureByteStride == y.StructureByteStride;
    }
    if (da == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC x{}, y{};
        static_cast<ID3D11Texture2D*>(a)->GetDesc(&x);
        static_cast<ID3D11Texture2D*>(b)->GetDesc(&y);
        return x.Width == y.Width && x.Height == y.Height && x.Format == y.Format &&
               x.MipLevels == y.MipLevels && x.ArraySize == y.ArraySize;
    }
    return false;
}

void shareExposure(ID3D11DeviceContext* ctx, ID3D11UnorderedAccessView* const* first,
                   ID3D11UnorderedAccessView* const* second) {
    State* s = g_state;
    uint32_t copied = 0, skipped = 0;

    for (uint32_t slot = 0; slot < 4; ++slot) {
        if ((s->copyMask & (1u << slot)) == 0) continue;
        if (!first[slot] || !second[slot]) continue;

        ID3D11Resource* a = nullptr;
        ID3D11Resource* b = nullptr;
        first[slot]->GetResource(&a);
        second[slot]->GetResource(&b);

        if (copyCompatible(a, b)) {
            if (s->copyBtoA) ctx->CopyResource(a, b);
            else             ctx->CopyResource(b, a);
            ++copied;
        } else {
            ++skipped;
        }
        if (a) a->Release();
        if (b) b->Release();
    }

    if (++s->applied == 1) {
        if (copied == 0) {
            s->rejected = true;
            Log::get().note("exposure fix DISABLED: no compatible resource pairs "
                            "(mask 0x%X, %u skipped). The configured shader is not the "
                            "exposure pass on this game build.", s->copyMask, skipped);
        } else {
            Log::get().note("exposure fix ACTIVE: sharing %u slot(s) %s each frame",
                            copied,
                            s->copyBtoA ? "second eye -> first" : "first eye -> second");
        }
    }
}

void STDMETHODCALLTYPE hookedCSSetShader(ID3D11DeviceContext* self, void* shader,
                                         ID3D11ClassInstance* const* inst, UINT n) {
    g_state->curCS = shader;
    g_state->realCSSetShader(self, shader, inst, n);
}

void STDMETHODCALLTYPE hookedCSSetUAVs(ID3D11DeviceContext* self, UINT start, UINT n,
                                       ID3D11UnorderedAccessView* const* uavs,
                                       const UINT* counts) {
    State* s = g_state;
    for (UINT i = 0; i < n && uavs; ++i) {
        const UINT slot = start + i;
        if (slot < 4) s->curUav[slot] = uavs[i];
    }
    s->realCSSetUAVs(self, start, n, uavs, counts);
}

void STDMETHODCALLTYPE hookedDispatch(ID3D11DeviceContext* self, UINT x, UINT y, UINT z) {
    State* s = g_state;
    const bool isTarget = s->enabled && !s->rejected && s->targetHash != 0 &&
                          hashOf(s->curCS) == s->targetHash;

    s->realDispatch(self, x, y, z);
    if (!isTarget) return;

    guardedBudget(g_budget, [&] {
        ++s->seenThisFrame;
        if (s->seenThisFrame == 1) {
            for (uint32_t i = 0; i < 4; ++i) {
                s->firstEye[i] = static_cast<ID3D11UnorderedAccessView*>(s->curUav[i]);
            }
        } else if (s->seenThisFrame == 2) {
            ID3D11UnorderedAccessView* second[4];
            for (uint32_t i = 0; i < 4; ++i) {
                second[i] = static_cast<ID3D11UnorderedAccessView*>(s->curUav[i]);
            }
            shareExposure(self, s->firstEye, second);
        }
    });
}

}  // namespace

void registerShaderHash(void* shader, uint64_t hash) {
    if (!g_state || !shader || !g_state->lockReady) return;
    EnterCriticalSection(&g_state->lock);
    g_state->shaderHashes[shader] = hash;
    LeaveCriticalSection(&g_state->lock);
}

void exposureFixFrameBoundary() {
    if (!g_state) return;
    g_state->seenThisFrame = 0;
    for (uint32_t i = 0; i < 4; ++i) g_state->firstEye[i] = nullptr;
}

void toggleExposureFix() {
    State* s = g_state;
    if (!s || !s->hook.committed() || s->targetHash == 0) return;
    s->enabled = !s->enabled;
    if (s->enabled) s->rejected = false;
    Log::get().note("exposure fix toggled %s (applied %llu times so far)",
                    s->enabled ? "ON" : "OFF",
                    static_cast<unsigned long long>(s->applied));
}

bool exposureFixEnabled() { return g_state && g_state->enabled; }

void installExposureFix(ID3D11Device* device) {
    if (!device || g_state) return;

    Config& cfg = Config::get();
    const std::string hashText = cfg.getString("fix.b1_exposure_cs", "");
    if (hashText.empty()) {
        Log::get().note("exposure fix: no shader configured; not installing");
        return;
    }

    ID3D11DeviceContext* ctx = nullptr;
    device->GetImmediateContext(&ctx);
    if (!ctx) return;

    g_state = new State();
    InitializeCriticalSection(&g_state->lock);
    g_state->lockReady = true;
    g_state->targetHash = strtoull(hashText.c_str(), nullptr, 16);
    g_state->enabled = cfg.getBool("fix.b1_share_exposure", true);
    g_state->copyMask =
        static_cast<uint32_t>(cfg.getInt("fix.b1_copy_uav_mask", 0xF)) & 0xF;
    g_state->copyBtoA = cfg.getBool("fix.b1_copy_second_to_first", false);

    State& s = *g_state;
    if (!s.hook.attach(ctx) || s.hook.executablePrefix() <= kHighestSlotUsed) {
        Log::get().note("exposure fix: context vtable unusable; not installing");
        s.hook.uninstall();
        ctx->Release();
        return;
    }

    s.hook.replace(kSlotCSSetShader, &hookedCSSetShader,
                   reinterpret_cast<void**>(&s.realCSSetShader));
    s.hook.replace(kSlotCSSetUAVs, &hookedCSSetUAVs,
                   reinterpret_cast<void**>(&s.realCSSetUAVs));
    s.hook.replace(kSlotDispatch, &hookedDispatch,
                   reinterpret_cast<void**>(&s.realDispatch));

    if (!s.hook.commit()) {
        Log::get().note("exposure fix: vtable commit failed; not installing");
        s.hook.uninstall();
        ctx->Release();
        return;
    }

    Log::get().note("exposure fix installed on %p (%zu methods), currently %s",
                    static_cast<void*>(ctx), s.hook.executablePrefix(),
                    s.enabled ? "ON" : "off");
    ctx->Release();
}

void shutdownExposureFix() {
    if (!g_state) return;
    g_state->enabled = false;
    g_state->hook.uninstall();
    if (g_state->lockReady) {
        DeleteCriticalSection(&g_state->lock);
        g_state->lockReady = false;
    }
}

}  // namespace edvr
