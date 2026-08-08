#include "proxy.h"

#include <cstdio>
#include <vector>

#include "log.h"

namespace edvr {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int need = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (need <= 0) return std::wstring();
    std::vector<wchar_t> buf(need, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, buf.data(), need);
    return std::wstring(buf.data());
}

bool isAbsolutePath(const std::wstring& p) {
    if (p.size() >= 2 && p[1] == L':') return true;
    if (p.size() >= 2 && (p[0] == L'\\' || p[0] == L'/')) return true;
    return false;
}

}  // namespace

namespace {
// Builds this fix has actually been verified against.
// Adding a build here is a claim that someone re-ran the capture and confirmed
// the hashes, not that it probably still works.
const char* const kVerifiedBuilds[] = {"330683"};
}  // namespace

std::string gameBuildVersion() {
    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return std::string();

    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(exePath, &handle);
    if (size == 0) return std::string();

    std::vector<uint8_t> data(size);
    if (!GetFileVersionInfoW(exePath, handle, size, data.data())) return std::string();

    struct LangCodepage { WORD language, codePage; };
    LangCodepage* lang = nullptr;
    UINT langBytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&lang), &langBytes) ||
        langBytes < sizeof(LangCodepage)) {
        return std::string();
    }

    wchar_t query[128];
    _snwprintf_s(query, _TRUNCATE, L"\\StringFileInfo\\%04x%04x\\FileVersion",
                 lang->language, lang->codePage);

    wchar_t* value = nullptr;
    UINT valueChars = 0;
    if (!VerQueryValueW(data.data(), query, reinterpret_cast<void**>(&value),
                        &valueChars) ||
        !value) {
        return std::string();
    }

    std::string out;
    for (UINT i = 0; i < valueChars && value[i]; ++i) {
        out.push_back(static_cast<char>(value[i]));
    }
    return out;
}

bool gameBuildIsVerified() {
    const std::string build = gameBuildVersion();
    if (build.empty()) return false;
    for (const char* known : kVerifiedBuilds) {
        if (build == known) return true;
    }
    return false;
}

void breadcrumb(const char* stage) {
    if (!stage) return;

    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, MAX_PATH) == 0) return;
    for (int i = static_cast<int>(wcslen(path)) - 1; i >= 0; --i) {
        if (path[i] == L'\\') { path[i] = 0; break; }
    }
    // Built by hand rather than with a formatting call: this runs under loader
    // lock and must not touch the CRT locale or heap.
    static const wchar_t kName[] = L"\\edvr_breadcrumbs.txt";
    if (wcslen(path) + wcslen(kName) >= MAX_PATH) return;
    wcscat_s(path, MAX_PATH, kName);

    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;

    char line[256];
    size_t n = 0;
    const DWORD tick = GetTickCount();
    // Fixed-width decimal tick, written digit by digit.
    for (int div = 100000000; div > 0; div /= 10) {
        const char digit = static_cast<char>('0' + ((tick / div) % 10));
        if (n || digit != '0' || div == 1) line[n++] = digit;
    }
    line[n++] = ' ';
    for (const char* p = stage; *p && n < sizeof(line) - 3; ++p) line[n++] = *p;
    line[n++] = '\r';
    line[n++] = '\n';

    DWORD written = 0;
    WriteFile(f, line, static_cast<DWORD>(n), &written, nullptr);
    CloseHandle(f);
}

void writeFatalNote(const std::wstring& dir, const wchar_t* text) {
    OutputDebugStringW(L"[edvr] ");
    OutputDebugStringW(text);
    OutputDebugStringW(L"\n");

    wchar_t path[MAX_PATH];
    _snwprintf_s(path, _TRUNCATE, L"%s\\edvr_FATAL.txt", dir.c_str());
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1024];
    const int n = _snwprintf_s(line, _TRUNCATE, L"[%04u-%02u-%02u %02u:%02u:%02u] %s\r\n",
                               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                               st.wSecond, text);
    if (n > 0) {
        DWORD written = 0;
        // UTF-16LE without a BOM appended is fine for a file that is only ever
        // read by a human in a text editor.
        WriteFile(f, line, static_cast<DWORD>(n * sizeof(wchar_t)), &written, nullptr);
    }
    CloseHandle(f);
}

HMODULE loadRealModule(const std::wstring& moduleDir, const std::string& configuredPath,
                       const wchar_t* systemFallback, const wchar_t* what) {
    if (!configuredPath.empty()) {
        std::wstring p = widen(configuredPath);
        if (!isAbsolutePath(p)) p = moduleDir + L"\\" + p;
        HMODULE m = LoadLibraryW(p.c_str());
        if (m) {
            Log::get().note("real %S loaded from configured path %S", what, p.c_str());
            return m;
        }
        wchar_t msg[768];
        _snwprintf_s(msg, _TRUNCATE,
                     L"could not load configured real %s at '%s' (error %lu)", what,
                     p.c_str(), GetLastError());
        writeFatalNote(moduleDir, msg);
        // Fall through to the system copy rather than failing outright.
    }

    if (systemFallback) {
        wchar_t sys[MAX_PATH]{};
        const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::wstring p = std::wstring(sys) + L"\\" + systemFallback;
            HMODULE m = LoadLibraryW(p.c_str());
            if (m) {
                Log::get().note("real %S loaded from %S", what, p.c_str());
                return m;
            }
            wchar_t msg[768];
            _snwprintf_s(msg, _TRUNCATE, L"could not load %s (error %lu)", p.c_str(),
                         GetLastError());
            writeFatalNote(moduleDir, msg);
        }
    }

    wchar_t msg[512];
    _snwprintf_s(msg, _TRUNCATE,
                 L"FATAL: no real %s could be loaded. The game will not work "
                 L"correctly. Remove the edvr proxy from the game directory.",
                 what);
    writeFatalNote(moduleDir, msg);
    return nullptr;
}

size_t resolveProcs(HMODULE real, const char* const* names, size_t count, void** procs,
                    void* unresolvedStub) {
    if (!real) return 0;
    size_t missing = 0;
    for (size_t i = 0; i < count; ++i) {
        void* p = reinterpret_cast<void*>(GetProcAddress(real, names[i]));
        if (!p) {
            ++missing;
            p = unresolvedStub;
        }
        procs[i] = p;
    }
    return missing;
}

}  // namespace edvr
