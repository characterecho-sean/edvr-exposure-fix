#include "log.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "config.h"

namespace edvr {
namespace {

// Per-buffer soft cap. Deep-profile draw logging can produce a lot; past this we
// drop records and count them rather than growing without bound.
constexpr size_t kBufferCapBytes = 8u * 1024u * 1024u;
constexpr DWORD  kFlushIntervalMs = 250;

}  // namespace

int64_t qpcNow() {
    LARGE_INTEGER v;
    QueryPerformanceCounter(&v);
    return v.QuadPart;
}

int64_t qpcFrequency() {
    static int64_t freq = [] {
        LARGE_INTEGER v;
        QueryPerformanceFrequency(&v);
        return v.QuadPart;
    }();
    return freq;
}

uint64_t fnv1a64(const void* data, size_t bytes) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < bytes; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

struct Log::Impl {
    std::vector<uint8_t> buf[2];
    std::atomic<int>     active{0};
    std::atomic_flag     spin = ATOMIC_FLAG_INIT;
    std::thread          flusher;
    std::atomic<bool>    stop{false};
    std::atomic<bool>    started{false};
    HANDLE               file = INVALID_HANDLE_VALUE;
    uint32_t             markerSeq = 0;
};

Log& Log::get() {
    static Log instance;
    return instance;
}

Log::~Log() { close(); }

void Log::lock() {
    while (m_impl->spin.test_and_set(std::memory_order_acquire)) {
        YieldProcessor();
    }
}

void Log::unlock() { m_impl->spin.clear(std::memory_order_release); }

bool Log::open(const std::wstring& dir, LogModule module, const wchar_t* tag) {
    if (m_open) return true;
    if (!Config::get().getBool("log.enabled", true)) return false;
    const int maxMb = Config::get().getInt("log.max_mb", 64);
    m_maxBytes = maxMb > 0 ? static_cast<uint64_t>(maxMb) * 1024ull * 1024ull : 0ull;

    m_impl = new Impl();
    m_impl->buf[0].reserve(1u << 20);
    m_impl->buf[1].reserve(1u << 20);
    m_dir = dir;

    // Created here rather than at config time: this is the first point at which
    // a file is definitely going to be written.
    ensureDirectory(dir);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t path[MAX_PATH];
    _snwprintf_s(path, _TRUNCATE,
                 L"%s\\edvr_%s_%04u%02u%02u_%02u%02u%02u_%lu.edvrlog",
                 dir.c_str(), tag, st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId());

    m_impl->file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m_impl->file == INVALID_HANDLE_VALUE) {
        delete m_impl;
        m_impl = nullptr;
        return false;
    }

    // File header: magic + format version, so the decoder can reject mismatches
    // before it tries to interpret a single record.
    const char magic[8] = {'E', 'D', 'V', 'R', 'L', 'O', 'G', '\0'};
    DWORD written = 0;
    WriteFile(m_impl->file, magic, sizeof(magic), &written, nullptr);
    uint32_t ver = kLogFormatVersion;
    WriteFile(m_impl->file, &ver, sizeof(ver), &written, nullptr);

    m_open = true;

    RecSessionInfo si{};
    si.qpcFrequency     = qpcFrequency();
    si.logFormatVersion = kLogFormatVersion;
    si.edvrBuild        = 0;
    si.pid              = GetCurrentProcessId();
    si.module           = static_cast<uint32_t>(module);
    emit(RecType::SessionInfo, &si, sizeof(si));
    marker(MarkerKind::SessionStart);
    return true;
}

void Log::startFlusherOnce() {
    // Never called from DllMain: the first emit happens from
    // VR_GetGenericInterface or D3D11CreateDevice, both well after loader lock.
    bool expected = false;
    if (!m_impl->started.compare_exchange_strong(expected, true)) return;
    m_impl->flusher = std::thread([this] { flusherMain(); });
}

void Log::flusherMain() {
    SetThreadDescription(GetCurrentThread(), L"edvr-log-flush");
    while (!m_impl->stop.load(std::memory_order_relaxed)) {
        Sleep(kFlushIntervalMs);
        lock();
        const int full = m_impl->active.load(std::memory_order_relaxed);
        m_impl->active.store(full ^ 1, std::memory_order_relaxed);
        unlock();
        writeBuffer(full);
    }
}

void Log::writeBuffer(int index) {
    std::vector<uint8_t>& b = m_impl->buf[index];
    if (b.empty()) return;

    if (m_maxBytes && m_bytesWritten >= m_maxBytes) {
        if (!m_capped) {
            m_capped = true;
            const char msg[] = "\n[edvr] log size cap reached; no further records "
                               "will be written. Raise log.max_mb to change this.\n";
            DWORD n = 0;
            WriteFile(m_impl->file, msg, sizeof(msg) - 1, &n, nullptr);
            FlushFileBuffers(m_impl->file);
        }
        b.clear();
        return;
    }

    DWORD written = 0;
    WriteFile(m_impl->file, b.data(), static_cast<DWORD>(b.size()), &written, nullptr);
    m_bytesWritten += written;
    b.clear();
}

void Log::emit(RecType type, const void* payload, size_t payloadBytes) {
    emit2(type, payload, payloadBytes, nullptr, 0);
}

void Log::emit2(RecType type, const void* payload, size_t payloadBytes,
                const void* tail, size_t tailBytes) {
    if (!m_open) return;
    startFlusherOnce();

    const size_t total = sizeof(RecHeader) + payloadBytes + tailBytes;
    if (total > 0xFFFF) {
        m_dropped++;
        return;
    }

    RecHeader h;
    h.type  = static_cast<uint16_t>(type);
    h.bytes = static_cast<uint16_t>(total);
    h.frame = m_frame;
    h.qpc   = qpcNow();

    if (m_maxBytes && m_bytesWritten >= m_maxBytes) {
        m_dropped++;
        return;
    }

    if (m_sync) {
        // Straight to disk under the same lock that orders buffered writes, so
        // records stay in sequence if the mode is toggled mid-session.
        uint8_t scratch[1024];
        if (total <= sizeof(scratch)) {
            uint8_t* p = scratch;
            memcpy(p, &h, sizeof(h));
            p += sizeof(h);
            if (payloadBytes) memcpy(p, payload, payloadBytes);
            p += payloadBytes;
            if (tailBytes) memcpy(p, tail, tailBytes);

            lock();
            DWORD written = 0;
            WriteFile(m_impl->file, scratch, static_cast<DWORD>(total), &written, nullptr);
            FlushFileBuffers(m_impl->file);
            m_bytesWritten += written;
            unlock();
            return;
        }
        m_dropped++;
        return;
    }

    lock();
    std::vector<uint8_t>& b = m_impl->buf[m_impl->active.load(std::memory_order_relaxed)];
    if (b.size() + total > kBufferCapBytes) {
        unlock();
        m_dropped++;
        return;
    }
    const size_t at = b.size();
    b.resize(at + total);
    uint8_t* p = b.data() + at;
    memcpy(p, &h, sizeof(h));
    p += sizeof(h);
    if (payloadBytes) memcpy(p, payload, payloadBytes);
    p += payloadBytes;
    if (tailBytes) memcpy(p, tail, tailBytes);
    unlock();
}

void Log::note(const char* fmt, ...) {
    if (!m_open) return;
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = _vsnprintf_s(text, sizeof(text), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    emit2(RecType::Note, nullptr, 0, text, static_cast<size_t>(n));
}

void Log::marker(MarkerKind kind) {
    if (!m_open) return;
    RecMarker m{};
    m.kind = static_cast<uint32_t>(kind);
    m.seq  = ++m_impl->markerSeq;
    emit(RecType::Marker, &m, sizeof(m));
}

void Log::detachDuringProcessExit() {
    if (!m_open || !m_impl) return;

    // Clearing this first makes every subsequent emit() and note() a no-op,
    // including any that the guard filter below would otherwise trigger, and
    // makes the close() in ~Log return immediately at CRT teardown.
    m_open = false;
    m_impl->stop.store(true);

    // Best effort, unlocked and unguarded by the spinlock: a terminated flusher
    // may still hold it, and blocking here would hang the process instead of
    // just losing a few records. A torn tail record is fine -- the decoder
    // stops at the last complete one.
    __try {
        for (int i = 0; i < 2; ++i) {
            std::vector<uint8_t>& b = m_impl->buf[i];
            if (b.empty()) continue;
            DWORD written = 0;
            WriteFile(m_impl->file, b.data(), static_cast<DWORD>(b.size()), &written,
                      nullptr);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // The buffers were mid-update when their writer was killed. Nothing to
        // recover; the file still holds everything flushed before this.
    }

    if (m_impl->file != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(m_impl->file);
        CloseHandle(m_impl->file);
        m_impl->file = INVALID_HANDLE_VALUE;
    }

    // m_impl is deliberately leaked. Freeing it would run a std::thread
    // destructor on a dead thread and call the heap allocator, either of which
    // can fault if the terminated flusher held the heap lock. The process is
    // going away; the OS reclaims it.
}

void Log::close() {
    if (!m_open || !m_impl) return;
    m_open = false;

    if (m_impl->started.load()) {
        m_impl->stop.store(true);
        if (m_impl->flusher.joinable()) m_impl->flusher.join();
    }
    writeBuffer(0);
    writeBuffer(1);
    if (m_impl->file != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(m_impl->file);
        CloseHandle(m_impl->file);
        m_impl->file = INVALID_HANDLE_VALUE;
    }
    delete m_impl;
    m_impl = nullptr;
}

}  // namespace edvr
