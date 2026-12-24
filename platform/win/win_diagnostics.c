// Local, bounded diagnostics. Never capture memory, user input or full module paths.
#include <windows.h>
#include <shlobj.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define LOG_LIMIT (256 * 1024)
#define BUILD_RESOURCE 100
#define MAX_FRAMES 24

static HANDLE activity = INVALID_HANDLE_VALUE;
static HANDLE crashes = INVALID_HANDLE_VALUE;
static wchar_t activity_path[MAX_PATH];
static char build_id[64] = "development";
static ULONGLONG started;
static volatile LONG handling_fault;
static LPTOP_LEVEL_EXCEPTION_FILTER previous_filter;

static BOOL write_line(HANDLE file, const char *line, int len) {
    DWORD written = 0;
    return file != INVALID_HANDLE_VALUE && len > 0 &&
           WriteFile(file, line, (DWORD)len, &written, NULL) && written == (DWORD)len;
}

static HANDLE open_log(const wchar_t *path) {
    return CreateFileW(path, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ,
                       NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

static BOOL full(HANDLE file) {
    LARGE_INTEGER size;
    return GetFileSizeEx(file, &size) && size.QuadPart >= LOG_LIMIT;
}

static HANDLE rotate(HANDLE file, const wchar_t *path) {
    wchar_t old[MAX_PATH];
    if (swprintf_s(old, ARRAYSIZE(old), L"%ls.1", path) < 0) return file;
    CloseHandle(file);
    if (!MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING)) return INVALID_HANDLE_VALUE;
    return open_log(path);
}

static const char *previous_session(HANDLE file) {
    static const char end[] = " event=exit\r\n";
    LARGE_INTEGER size, back;
    if (!GetFileSizeEx(file, &size)) return "unknown";
    if (!size.QuadPart) return "none";
    char tail[sizeof(end)-1];
    back.QuadPart = -(LONGLONG)sizeof(tail);
    DWORD n = 0;
    if (!SetFilePointerEx(file, back, NULL, FILE_END) ||
        !ReadFile(file, tail, sizeof(tail), &n, NULL) || n != sizeof(tail)) return "unknown";
    return memcmp(tail, end, sizeof(tail)) == 0 ? "clean" : "incomplete";
}

static void timestamp(char *out, size_t capacity) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    snprintf(out, capacity, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
}

// UI thread only. All callers supply fixed event names, never application data.
static void event(const char *name) {
    if (activity == INVALID_HANDLE_VALUE) return;
    if (full(activity)) activity = rotate(activity, activity_path);
    char time[32], line[256];
    timestamp(time, sizeof(time));
    int n = snprintf(line, sizeof(line), "%s pid=%lu build=%s event=%s\r\n",
                     time, GetCurrentProcessId(), build_id, name);
    if (n > 0 && n < (int)sizeof(line) && !write_line(activity, line, n)) {
        CloseHandle(activity);
        activity = INVALID_HANDLE_VALUE;
    }
}

void ct_log_event(const uint8_t *name, uint64_t len) {
    if (!name || !len || len > 32) return;
    char label[33];
    for (uint64_t i = 0; i < len; ++i) {
        if ((name[i] < 'a' || name[i] > 'z') && name[i] != '_') return;
        label[i] = (char)name[i];
    }
    label[len] = 0;
    event(label);
}

static BOOL log_frame(unsigned index, uintptr_t pc) {
    MEMORY_BASIC_INFORMATION region;
    if (!VirtualQuery((void *)pc, &region, sizeof(region)) ||
        region.Type != MEM_IMAGE || region.State != MEM_COMMIT) return FALSE;
    HMODULE module = (HMODULE)region.AllocationBase;
    wchar_t path[MAX_PATH];
    char name[96] = "unknown";
    DWORD count = GetModuleFileNameW(module, path, ARRAYSIZE(path));
    if (count && count < ARRAYSIZE(path)) {
        const wchar_t *base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        size_t i = 0;
        for (; base[i] && i < sizeof(name)-1; ++i) {
            wchar_t ch = base[i];
            name[i] = (ch >= 33 && ch <= 126 && ch != ':' && ch != '/') ? (char)ch : '_';
        }
        name[i] = 0;
    }
    char line[160];
    int n = snprintf(line, sizeof(line), "  #%02u %s+0x%llX\r\n",
                     index, name, (unsigned long long)(pc - (uintptr_t)module));
    return n > 0 && n < (int)sizeof(line) && write_line(crashes, line, n);
}

// Walk from the saved fault context, not the handler's own call stack.
// The Windows x64 unwind tables need no symbol server or runtime PDB.
static void log_stack(CONTEXT *context) {
#if defined(_M_X64) || defined(__x86_64__)
    CONTEXT frame = *context;
    DWORD64 low, high;
    GetCurrentThreadStackLimits(&low, &high);
    for (unsigned i = 0; i < MAX_FRAMES && frame.Rip; ++i) {
        if (!log_frame(i, frame.Rip)) break;
        DWORD64 sp = frame.Rsp, base = 0;
        if (sp < low || sp > high - sizeof(DWORD64)) break;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(frame.Rip, &base, NULL);
        if (function) {
            PVOID data;
            DWORD64 establisher;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, frame.Rip, function, &frame, &data, &establisher, NULL);
        } else {
            // A leaf function has no unwind entry and its return address is at RSP.
            frame.Rip = *(const DWORD64 *)(uintptr_t)sp;
            frame.Rsp += sizeof(DWORD64);
        }
        if (frame.Rsp <= sp) break;
    }
#else
    (void)context;
#endif
}

static void record_fault(const char *kind, DWORD code, CONTEXT *context) {
    if (crashes == INVALID_HANDLE_VALUE || InterlockedExchange(&handling_fault, 1)) return;
    char time[32], line[256];
    timestamp(time, sizeof(time));
    int n = snprintf(line, sizeof(line),
        "%s pid=%lu tid=%lu build=%s uptime_ms=%llu event=%s code=0x%08lX\r\n",
        time, GetCurrentProcessId(), GetCurrentThreadId(), build_id, GetTickCount64()-started, kind, code);
    // Preserve the basic fault even if the stack is damaged.
    if (n <= 0 || n >= (int)sizeof(line) || !write_line(crashes, line, n)) return;
    FlushFileBuffers(crashes);
    log_stack(context);
    FlushFileBuffers(crashes);
}

static LONG WINAPI unhandled(EXCEPTION_POINTERS *fault) {
    record_fault("exception", fault->ExceptionRecord->ExceptionCode, fault->ContextRecord);
    return previous_filter ? previous_filter(fault) : EXCEPTION_CONTINUE_SEARCH;
}

static void aborted(int number) {
    CONTEXT context;
    RtlCaptureContext(&context);
    record_fault("abort", (DWORD)number, &context);
}

static void load_build_id(void) {
    HRSRC resource = FindResourceW(NULL, MAKEINTRESOURCEW(BUILD_RESOURCE), RT_RCDATA);
    if (!resource) return;
    DWORD n = SizeofResource(NULL, resource);
    HGLOBAL handle = LoadResource(NULL, resource);
    const void *data = handle ? LockResource(handle) : NULL;
    if (!data || !n || n >= sizeof(build_id)) return;
    memcpy(build_id, data, n);
    build_id[n] = 0;
}

void ct_log_start(const uint8_t *dir, uint64_t len) {
    if (!dir || !len || len >= MAX_PATH * 4 || started) return;
    started = GetTickCount64();
    wchar_t raw[MAX_PATH], root[MAX_PATH], folder[MAX_PATH], crash_path[MAX_PATH];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)dir, (int)len, raw, MAX_PATH-1);
    if (!count) return;
    raw[count] = 0;
    DWORD size = GetFullPathNameW(raw, MAX_PATH, root, NULL);
    if (!size || size >= MAX_PATH - 24) return;
    swprintf_s(folder, MAX_PATH, L"%ls\\logs", root);
    int result = SHCreateDirectoryExW(NULL, folder, NULL);
    if (result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS) return;
    swprintf_s(activity_path, MAX_PATH, L"%ls\\activity.log", folder);
    swprintf_s(crash_path, MAX_PATH, L"%ls\\crash.log", folder);
    load_build_id();
    activity = open_log(activity_path);
    crashes = open_log(crash_path);
    if (crashes != INVALID_HANDLE_VALUE && full(crashes)) crashes = rotate(crashes, crash_path);
    if (crashes != INVALID_HANDLE_VALUE) {
        ULONG reserve = 64 * 1024;
        SetThreadStackGuarantee(&reserve);
        previous_filter = SetUnhandledExceptionFilter(unhandled);
        signal(SIGABRT, aborted);
    }
    if (activity != INVALID_HANDLE_VALUE) {
        char start[80];
        snprintf(start, sizeof(start), "start previous=%s crash_log=%s", previous_session(activity),
                 crashes == INVALID_HANDLE_VALUE ? "unavailable" : "ready");
        event(start);
    }
}

void ct_log_stop(void) {
    event("exit");
    if (activity != INVALID_HANDLE_VALUE) CloseHandle(activity);
    activity = INVALID_HANDLE_VALUE;
    // Keep the exception handler and its handle available through CRT teardown.
}
