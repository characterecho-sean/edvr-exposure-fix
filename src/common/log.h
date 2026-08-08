// EDVR event log.
//
// Small and deliberately dull: it records which game build is running, whether
// the fix installed, and whether it engaged. That is what makes a bug report
// actionable, and it is all this needs to do.
//
// Records are fixed-size PODs written into a double-buffered byte ring and
// flushed by a background thread, because the alternative is formatting text on
// the render thread at 90Hz.
#pragma once

#include <cstdarg>
#include <cstdint>
#include <string>

namespace edvr {

constexpr uint32_t kLogFormatVersion = 1;

enum class RecType : uint16_t {
    SessionInfo = 1,
    Note        = 2,   // UTF-8 text, variable length
    Marker      = 3,
};

enum class MarkerKind : uint32_t {
    UserHotkey   = 0,
    SessionStart = 4,
};

#pragma pack(push, 1)

struct RecHeader {
    uint16_t type;
    uint16_t bytes;   // total record size including this header
    uint32_t frame;
    int64_t  qpc;
};

struct RecSessionInfo {
    int64_t  qpcFrequency;
    uint32_t logFormatVersion;
    uint32_t edvrBuild;
    uint32_t pid;
    uint32_t module;
};

struct RecMarker {
    uint32_t kind;
    uint32_t seq;
};

#pragma pack(pop)

enum LogModule : uint32_t { kModuleD3D11 = 0 };

class Log {
public:
    static Log& get();

    bool open(const std::wstring& dir, LogModule module, const wchar_t* tag);

    // Normal teardown: stops and joins the flusher, releases everything.
    void close();

    // Teardown for DLL_PROCESS_DETACH during process termination.
    //
    // By then Windows has already terminated every other thread -- possibly
    // while one held our spinlock, or the process heap lock. So this must never
    // join a thread, never take the spinlock, and never free heap. It writes
    // what it can and leaves the rest for the OS.
    void detachDuringProcessExit();

    void emit(RecType type, const void* payload, size_t payloadBytes);
    void emit2(RecType type, const void* payload, size_t payloadBytes,
               const void* tail, size_t tailBytes);

    void note(const char* fmt, ...);
    void marker(MarkerKind kind);

    void     setSynchronous(bool on) { m_sync = on; }
    void     setFrame(uint32_t f) { m_frame = f; }
    uint32_t frame() const { return m_frame; }
    uint32_t nextFrame() { return ++m_frame; }

    bool     isOpen() const { return m_open; }
    uint64_t dropped() const { return m_dropped; }
    const std::wstring& dir() const { return m_dir; }

private:
    Log() = default;
    ~Log();
    Log(const Log&) = delete;
    Log& operator=(const Log&) = delete;

    void lock();
    void unlock();
    void startFlusherOnce();
    void flusherMain();
    void writeBuffer(int index);

    struct Impl;
    Impl* m_impl = nullptr;

    std::wstring m_dir;
    volatile uint32_t m_frame = 0;
    volatile uint64_t m_dropped = 0;
    bool m_open = false;
    bool m_sync = false;

    // Hard ceiling on the file, so a long session cannot fill a disk.
    uint64_t m_maxBytes = 0;      // 0 = unlimited
    uint64_t m_bytesWritten = 0;
    bool     m_capped = false;
};

uint64_t fnv1a64(const void* data, size_t bytes);
int64_t  qpcNow();
int64_t  qpcFrequency();

}  // namespace edvr
