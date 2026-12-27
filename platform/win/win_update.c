#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdlib.h>
#include <wchar.h>
#include "../update.h"

#define WIDE_LITERAL(s) L##s
#define WIDE(s) WIDE_LITERAL(s)
static HANDLE process, output;

uint64_t ct_update_version(uint8_t *out, uint64_t cap) {
    return copy_app_version(out, cap, CT_APP_VERSION);
}

uint32_t ct_update_open(void) {
    return (INT_PTR)ShellExecuteW(NULL, L"open", WIDE(CT_RELEASE_URL), NULL, NULL, SW_SHOWNORMAL) > 32;
}

// Preserve access to gh's own login and OS credential store. No application tokens.
static wchar_t *cli_environment(void) {
    static const wchar_t *entries[] = {
        L"APPDATA", L"GH_CONFIG_DIR", L"GH_NO_EXTENSION_UPDATE_NOTIFIER=1", L"GH_NO_INTERACTIVE=1",
        L"GH_NO_UPDATE_NOTIFIER=1", L"GH_PROMPT_DISABLED=1", L"LOCALAPPDATA", L"SYSTEMROOT", L"USERPROFILE"
    };
    const DWORD cap = 32767;
    wchar_t *block = calloc(cap, sizeof(wchar_t));
    if (!block) return NULL;
    DWORD used = 0;
    for (size_t i = 0; i < sizeof(entries) / sizeof(*entries); ++i) {
        const wchar_t *key = entries[i];
        DWORD len = (DWORD)wcslen(key);
        if (used + len + 3 >= cap) goto error;
        memcpy(block + used, key, len * sizeof(wchar_t));
        if (wcschr(key, L'=')) {
            used += len + 1;
            continue;
        }
        DWORD offset = used + len + 1;
        DWORD n = GetEnvironmentVariableW(key, block + offset, cap - offset - 1);
        if (n >= cap - offset - 1) goto error;
        if (!n) continue;
        block[used + len] = L'=';
        used = offset + n + 1;
    }
    block[used] = 0;
    return block;
error:
    free(block);
    return NULL;
}

static int32_t start_update_check(const wchar_t *exe, const wchar_t *dir) {
    if (process) return -1;
    wchar_t args[] = L"gh.exe api --hostname github.com " WIDE(CT_RELEASE_API)
                     L" --jq \"" WIDE(CT_RELEASE_QUERY) L"\"";
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE sink = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, 0, NULL);
    if (sink == INVALID_HANDLE_VALUE) return -1;
    HANDLE writer = NULL;
    wchar_t *env = cli_environment();
    if (env && CreatePipe(&output, &writer, &sa, 0) && SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0)) {
        HANDLE allowed[] = {sink, writer};
        STARTUPINFOEXW info = {0};
        info.StartupInfo.cb = sizeof(info);
        info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        info.StartupInfo.hStdInput = sink;
        info.StartupInfo.hStdError = sink;
        info.StartupInfo.hStdOutput = writer;
        SIZE_T len = 0;
        InitializeProcThreadAttributeList(NULL, 1, 0, &len);
        info.lpAttributeList = malloc(len);
        if (info.lpAttributeList && InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &len)) {
            PROCESS_INFORMATION child = {0};
            if (UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          allowed, sizeof(allowed), NULL, NULL) &&
                CreateProcessW(exe, args, NULL, NULL, TRUE,
                               CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                               env, dir, &info.StartupInfo, &child)) {
                CloseHandle(child.hThread);
                process = child.hProcess;
            }
            DeleteProcThreadAttributeList(info.lpAttributeList);
        }
        free(info.lpAttributeList);
    }
    free(env);
    CloseHandle(sink);
    if (writer) CloseHandle(writer);
    if (!process && output) { CloseHandle(output); output = NULL; }
    return process ? 1 : -1;
}

int32_t ct_update_start(void) {
    wchar_t dir[MAX_PATH], exe[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, dir)) ||
        swprintf(exe, MAX_PATH, L"%ls\\GitHub CLI\\gh.exe", dir) < 0 ||
        GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return -2;
    return start_update_check(exe, dir);
}

void ct_update_stop(void) {
    if (!process) return;
    if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) TerminateProcess(process, 1);
    CloseHandle(process);
    CloseHandle(output);
    process = output = NULL;
}

int32_t ct_update_poll(uint8_t *out, uint64_t cap) {
    if (!process) return -1;
    DWORD status = WaitForSingleObject(process, 0);
    if (status == WAIT_TIMEOUT) return 0;
    DWORD code, size, got;
    BOOL ok = status == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code) && code == 0 && out &&
              PeekNamedPipe(output, NULL, 0, NULL, &size, NULL) && size && size < cap && size <= INT32_MAX &&
              ReadFile(output, out, size, &got, NULL) && got == size;
    ct_update_stop();
    return ok ? (int32_t)size : -1;
}
