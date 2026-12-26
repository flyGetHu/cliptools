// gRPC uses its own HTTP/2 + protobuf runtime. Keep request data off the command
// line and disk. The executable in the PE resource is the only trusted input.
#include "win_grpc.h"
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRPC_RESOURCE_ID 104
#define MAX_FRAME (6u * 1024u * 1024u)

static void release(HANDLE *h) {
    if (*h && *h != INVALID_HANDLE_VALUE) CloseHandle(*h);
    *h = NULL;
}

static BOOL send_all(HANDLE pipe, const void *bytes, DWORD size) {
    DWORD written = 0;
    return !size || (WriteFile(pipe, bytes, size, &written, NULL) && written == size);
}

// Close the write handle before CreateProcess, then keep a verified read-only
// handle open to exclude replacements between verification and launch.
static HANDLE extract_client(const uint8_t *image, DWORD size, wchar_t *filename) {
    HANDLE file = CreateFileW(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    BOOL ok = send_all(file, image, size);
    release(&file);
    if (!ok) return NULL;
    file = CreateFileW(filename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER length;
    ok = GetFileSizeEx(file, &length) && length.QuadPart == size;
    for (DWORD offset = 0; ok && offset < size;) {
        uint8_t chunk[16384];
        DWORD n = size - offset < sizeof(chunk) ? size - offset : sizeof(chunk);
        DWORD got = 0;
        ok = ReadFile(file, chunk, n, &got, NULL) && got == n && !memcmp(chunk, image + offset, got);
        offset += got;
    }
    if (!ok) release(&file);
    return file;
}

static BOOL launch_client(const wchar_t *filename, const wchar_t *dir, HANDLE job,
                          HANDLE input, HANDLE output, PROCESS_INFORMATION *child) {
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE sink = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, NULL);
    if (sink == INVALID_HANDLE_VALUE) return FALSE;
    HANDLE allowed[] = {input, output, sink};
    STARTUPINFOEXW info = {0};
    info.StartupInfo.cb = sizeof(info);
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = input;
    info.StartupInfo.hStdOutput = output;
    info.StartupInfo.hStdError = sink;
    SIZE_T len = 0;
    InitializeProcThreadAttributeList(NULL, 2, 0, &len);
    info.lpAttributeList = malloc(len);
    BOOL started = FALSE;
    if (info.lpAttributeList && InitializeProcThreadAttributeList(info.lpAttributeList, 2, 0, &len)) {
        if (UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                      allowed, sizeof(allowed), NULL, NULL) &&
            UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                      &job, sizeof(job), NULL, NULL)) {
            started = CreateProcessW(filename, NULL, NULL, NULL, TRUE,
                                     CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                     NULL, dir, &info.StartupInfo, child);
        }
        DeleteProcThreadAttributeList(info.lpAttributeList);
    }
    free(info.lpAttributeList);
    release(&sink);
    return started;
}

typedef struct {
    HANDLE process;
    volatile LONG *cancelled;
    DWORD timeout_ms;
    BOOL timed_out;
} ClientWatch;

// A blocking ReadFile/WriteFile on an anonymous pipe must also be cancellable.
static DWORD WINAPI monitor_client(LPVOID param) {
    ClientWatch *watch = param;
    ULONGLONG start = GetTickCount64();
    while (WaitForSingleObject(watch->process, 20) == WAIT_TIMEOUT) {
        // Allow the helper to return its regular DeadlineExceeded status first.
        watch->timed_out = GetTickCount64() - start >= (ULONGLONG)watch->timeout_ms + 1000u;
        if (watch->timed_out || InterlockedCompareExchange(watch->cancelled, 0, 0)) {
            TerminateProcess(watch->process, ERROR_CANCELLED);
            break;
        }
    }
    return 0;
}

static BOOL read_response(HANDLE pipe, uint8_t **bytes, size_t *len) {
    uint8_t buffer[16384];
    DWORD got = 0;
    size_t cap = 0;
    while (ReadFile(pipe, buffer, sizeof(buffer), &got, NULL) && got) {
        if (*len + got > MAX_FRAME) return FALSE;
        if (*len + got > cap) {
            cap = (*len + got) * 2;
            void *new_buf = realloc(*bytes, cap);
            if (!new_buf) return FALSE;
            *bytes = new_buf;
        }
        memcpy(*bytes + *len, buffer, got);
        *len += got;
    }
    return GetLastError() == ERROR_BROKEN_PIPE && *len >= 48;
}

const char *ct_grpc_run(const HttpJob *request, volatile LONG *cancelled, uint8_t **output, size_t *length) {
    if (request->url_len > 65536 || request->headers_len > (1u << 20) || request->body_len > (4u << 20))
        return "gRPC 请求过大，地址、元数据和正文上限分别为 64 KiB、1 MiB 和 4 MiB";
    HRSRC info = FindResourceW(NULL, MAKEINTRESOURCEW(GRPC_RESOURCE_ID), RT_RCDATA);
    HGLOBAL data = info ? LoadResource(NULL, info) : NULL;
    const uint8_t *image = data ? LockResource(data) : NULL;
    DWORD size = info ? SizeofResource(NULL, info) : 0;
    if (!image || !size) return "此开发版本缺少 gRPC 资源，请使用完整安装包或运行 build-installer.ps1 -GrpcOnly";

    wchar_t temp[MAX_PATH], dir[MAX_PATH], filename[MAX_PATH], id[40];
    GUID guid;
    DWORD n = GetTempPathW(MAX_PATH, temp);
    if (!n || n >= MAX_PATH || FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(&guid, id, 40) ||
        swprintf_s(dir, MAX_PATH, L"%lscliptools-%ls", temp, id) < 0 ||
        swprintf_s(filename, MAX_PATH, L"%ls\\grpc.exe", dir) < 0 || !CreateDirectoryW(dir, NULL))
        return "无法创建 gRPC 临时目录，请检查目录权限和路径长度";

    const char *error = "无法启动内置 gRPC 客户端，请检查临时目录权限";
    HANDLE file = extract_client(image, size, filename);
    HANDLE child_in = NULL, child_out = NULL, input = NULL, output_pipe = NULL;
    HANDLE monitor = NULL, job = NULL;
    PROCESS_INFORMATION child = {0};
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ClientWatch watch = {0};
    job = CreateJobObjectW(NULL, NULL);
    if (!file || !job || InterlockedCompareExchange(cancelled, 0, 0) ||
        !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !CreatePipe(&child_in, &input, &sa, 0) || !CreatePipe(&output_pipe, &child_out, &sa, 0) ||
        !SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(output_pipe, HANDLE_FLAG_INHERIT, 0) ||
        !launch_client(filename, dir, job, child_in, child_out, &child)) goto done;
    release(&child_in);
    release(&child_out);
    watch.process = child.hProcess;
    watch.cancelled = cancelled;
    watch.timeout_ms = request->timeout_ms;
    monitor = CreateThread(NULL, 0, monitor_client, &watch, 0, NULL);
    if (!monitor) goto done;

    error = "内置 gRPC 客户端通信失败";
    const DWORD header[] = {request->timeout_ms, request->insecure, (DWORD)request->url_len,
                            (DWORD)request->headers_len, (DWORD)request->body_len};
    if (!send_all(input, header, sizeof(header)) || !send_all(input, request->url, (DWORD)request->url_len) ||
        !send_all(input, request->headers, (DWORD)request->headers_len) ||
        !send_all(input, request->body, (DWORD)request->body_len)) goto done;
    release(&input);
    DWORD status;
    if (read_response(output_pipe, output, length) &&
        WaitForSingleObject(child.hProcess, INFINITE) == WAIT_OBJECT_0 &&
        GetExitCodeProcess(child.hProcess, &status) && status == EXIT_SUCCESS) error = NULL;

done:
    release(&input);
    release(&output_pipe);
    release(&child_in);
    release(&child_out);
    release(&job);
    if (monitor) WaitForSingleObject(monitor, INFINITE);
    release(&monitor);
    if (child.hProcess) WaitForSingleObject(child.hProcess, INFINITE);
    release(&child.hThread);
    release(&child.hProcess);
    release(&file);
    DeleteFileW(filename);
    RemoveDirectoryW(dir);
    if (watch.timed_out) error = "gRPC 请求超时";
    if (error) {
        free(*output);
        *output = NULL;
        *length = 0;
    }
    return error;
}
