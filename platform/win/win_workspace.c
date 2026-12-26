// Separate API and tray processes share the data directory, never a GUI thread.
// The only request data sent between them is one in-memory cURL import.
#include "win_panel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern uint32_t ct_has_arg(const uint8_t *arg, uint64_t len);
extern void ct_log_event(const uint8_t *name, uint64_t len);
extern void ct_workspace_import_unconfirmed(void);

#define MAX_CURL (4u * 1024u * 1024u) // http/curl.blood
#define TRANSFER_TIMEOUT 10000
static const BYTE import_received = 1;

static BOOL workspace;
static HWND window;
static HANDLE launched;
static wchar_t activation[96], launcher[96], pipe_name[96];
static HANDLE pipe_end = INVALID_HANDLE_VALUE;
static ULONGLONG expiry;
static BYTE *outgoing;
static DWORD outgoing_len;
static BOOL check_import;

const wchar_t *ct_workspace_init(uint64_t key) {
    static const uint8_t flag[] = "--http-window";
    workspace = ct_has_arg(flag, sizeof(flag) - 1) != 0;
    swprintf_s(activation, ARRAYSIZE(activation), L"Local\\cliptools_http_activate_%016llx", key);
    swprintf_s(launcher, ARRAYSIZE(launcher), L"Local\\cliptools_launcher_%016llx", key);
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    swprintf_s(pipe_name, ARRAYSIZE(pipe_name), L"\\\\.\\pipe\\cliptools_curl_%lu_%016llx", session, key);
    return workspace ? activation : NULL;
}

BOOL ct_is_workspace(void) { return workspace; }

void ct_workspace_bind(HWND panel) {
    window = panel;
    SetPropW(panel, workspace ? activation : launcher, (HANDLE)1);
    check_import = workspace;
}

// Window titles can change. Match the data-directory role, actual binary and
// account before granting foreground permission, closing or sharing an import.
static BOOL same_user(HANDLE other) {
    HANDLE self_token, other_token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self_token)) return FALSE;
    BOOL same = FALSE;
    if (OpenProcessToken(other, TOKEN_QUERY, &other_token)) {
        union { TOKEN_USER user; BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } a, b;
        DWORD size;
        same = GetTokenInformation(self_token, TokenUser, &a, sizeof(a), &size) &&
               GetTokenInformation(other_token, TokenUser, &b, sizeof(b), &size) &&
               EqualSid(a.user.User.Sid, b.user.User.Sid);
        CloseHandle(other_token);
    }
    CloseHandle(self_token);
    return same;
}

typedef struct {
    const wchar_t *property;
    DWORD pid;
    HWND window;
    HANDLE process;
} Peer;

static BOOL CALLBACK find_peer(HWND hwnd, LPARAM context) {
    Peer *peer = (Peer *)context;
    if (!GetPropW(hwnd, peer->property)) return TRUE;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(hwnd, &pid) || !pid || pid == GetCurrentProcessId() ||
        (peer->pid && pid != peer->pid)) return TRUE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) return TRUE;
    wchar_t own[32768], other[32768];
    DWORD n = GetModuleFileNameW(NULL, own, ARRAYSIZE(own));
    DWORD count = ARRAYSIZE(other);
    if (!n || n >= ARRAYSIZE(own) || !QueryFullProcessImageNameW(process, 0, other, &count) ||
        _wcsicmp(own, other) != 0 || !same_user(process)) {
        CloseHandle(process);
        return TRUE;
    }
    peer->pid = pid;
    peer->window = hwnd;
    peer->process = process;
    return FALSE;
}

void ct_workspace_allow_foreground(void) {
    Peer peer = { .property = activation };
    EnumWindows(find_peer, (LPARAM)&peer);
    if (peer.process) {
        AllowSetForegroundWindow(peer.pid);
        CloseHandle(peer.process);
    }
}

static BOOL verify_pipe_peer(void) {
    Peer peer = { .property = workspace ? launcher : activation };
    BOOL found = workspace
        ? GetNamedPipeServerProcessId(pipe_end, &peer.pid)
        : GetNamedPipeClientProcessId(pipe_end, &peer.pid);
    if (!found || !peer.pid) return FALSE;
    EnumWindows(find_peer, (LPARAM)&peer);
    if (!peer.process) return FALSE;
    CloseHandle(peer.process);
    return TRUE;
}

static void clear_outgoing(void) {
    if (outgoing) {
        SecureZeroMemory(outgoing, outgoing_len);
        free(outgoing);
        outgoing = NULL;
        outgoing_len = 0;
    }
}

static void end_transfer(void) {
    if (pipe_end != INVALID_HANDLE_VALUE) CloseHandle(pipe_end);
    pipe_end = INVALID_HANDLE_VALUE;
    clear_outgoing();
}

static void fail_transfer(void) {
    static const uint8_t event[] = "workspace_transfer_failed";
    end_transfer();
    ct_log_event(event, sizeof(event) - 1);
    ct_workspace_import_unconfirmed();
}

static BOOL prepare_import(const uint8_t *curl, DWORD len) {
    if (pipe_end != INVALID_HANDLE_VALUE || !curl || len > MAX_CURL) return FALSE;
    pipe_end = CreateNamedPipeW(pipe_name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, len, sizeof(import_received), 0, NULL);
    if (pipe_end == INVALID_HANDLE_VALUE) return FALSE;
    outgoing = malloc(len);
    if (!outgoing) {
        end_transfer();
        return FALSE;
    }
    memcpy(outgoing, curl, len);
    outgoing_len = len;
    expiry = GetTickCount64() + TRANSFER_TIMEOUT;
    return TRUE;
}

// Advance the one-message pipe on the normal idle tick. Never wait for the
// other window to finish creating a GPU surface or handling a modal dialog.
void ct_workspace_pump(BOOL activated) {
    if (workspace) {
        if (pipe_end != INVALID_HANDLE_VALUE && GetTickCount64() >= expiry) end_transfer();
        if (activated) check_import = TRUE;
        return;
    }
    if (pipe_end == INVALID_HANDLE_VALUE) return;
    if (!outgoing) {
        // The write only reached the kernel. Confirm the API read the entire
        // command, even if this tick ran late, and never retry an uncertain send.
        BYTE receipt;
        DWORD got = 0;
        if (ReadFile(pipe_end, &receipt, sizeof(receipt), &got, NULL)) {
            if (got == sizeof(receipt) && receipt == import_received) end_transfer();
            else fail_transfer();
        } else if (GetLastError() != ERROR_NO_DATA || GetTickCount64() >= expiry) {
            fail_transfer();
        }
        return;
    }
    if (GetTickCount64() >= expiry) {
        fail_transfer();
        return;
    }
    if (ConnectNamedPipe(pipe_end, NULL)) return;
    DWORD error = GetLastError();
    if (error == ERROR_PIPE_LISTENING) return;
    DWORD sent = 0;
    if (error != ERROR_PIPE_CONNECTED || !verify_pipe_peer() ||
        !WriteFile(pipe_end, outgoing, outgoing_len, &sent, NULL) || (sent && sent != outgoing_len)) {
        fail_transfer();
        return;
    }
    // PIPE_NOWAIT message writes report zero while the full message cannot fit.
    if (sent) clear_outgoing();
}

uint64_t ct_workspace_curl(uint8_t *out, uint64_t cap) {
    if (!workspace || !window) return 0;
    if (pipe_end == INVALID_HANDLE_VALUE) {
        if (!check_import) return 0;
        check_import = FALSE;
        pipe_end = CreateFileW(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                               SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (pipe_end == INVALID_HANDLE_VALUE) return 0;
        if (!verify_pipe_peer()) {
            end_transfer();
            return 0;
        }
        expiry = GetTickCount64() + TRANSFER_TIMEOUT;
    }
    DWORD len = 0;
    if (!PeekNamedPipe(pipe_end, NULL, 0, NULL, &len, NULL) || len > MAX_CURL) {
        end_transfer();
        return 0;
    }
    if (!len || !out || cap < len) return len;
    DWORD got = 0;
    BOOL ok = ReadFile(pipe_end, out, len, &got, NULL) && got == len;
    if (ok) {
        DWORD sent = 0;
        if (!WriteFile(pipe_end, &import_received, sizeof(import_received), &sent, NULL) || sent != sizeof(import_received)) {
            // Keep the imported text. The launcher reports an unconfirmed handoff.
            static const uint8_t event[] = "workspace_receipt_failed";
            ct_log_event(event, sizeof(event) - 1);
        }
    }
    end_transfer();
    return ok ? len : 0;
}

static BOOL starting(void) {
    if (!launched) return FALSE;
    if (WaitForSingleObject(launched, 0) == WAIT_TIMEOUT) return TRUE;
    CloseHandle(launched);
    launched = NULL;
    return FALSE;
}

static BOOL launch_or_activate(void) {
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, activation);
    if (event) {
        ct_workspace_allow_foreground();
        BOOL ok = SetEvent(event);
        CloseHandle(event);
        return ok;
    }
    if (starting()) return TRUE;
    wchar_t exe[32768], args[] = L"cliptools.exe --http-window";
    DWORD n = GetModuleFileNameW(NULL, exe, ARRAYSIZE(exe));
    if (!n || n >= ARRAYSIZE(exe)) return FALSE;
    STARTUPINFOW startup = { .cb = sizeof(startup) };
    PROCESS_INFORMATION process;
    if (!CreateProcessW(exe, args, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL,
                        &startup, &process)) return FALSE;
    CloseHandle(process.hThread);
    launched = process.hProcess;
    AllowSetForegroundWindow(process.dwProcessId);
    return TRUE;
}

uint32_t ct_workspace_open(const uint8_t *curl, uint64_t len) {
    if (workspace || !window || len > MAX_CURL) return 0;
    if (len && !prepare_import(curl, (DWORD)len)) return 0;
    if (launch_or_activate()) return 1;
    if (len) end_transfer();
    return 0;
}

void ct_workspace_minimize(void) {
    if (workspace && window) ShowWindow(window, SW_MINIMIZE);
}

void ct_workspace_close(void) {
    end_transfer();
    if (workspace) return;
    Peer peer = { .property = activation };
    // If Quit immediately followed Open, WM_CLOSE must wait for the new HWND.
    ULONGLONG deadline = GetTickCount64() + 2500;
    for (;;) {
        EnumWindows(find_peer, (LPARAM)&peer);
        if (peer.window || !starting() || GetTickCount64() >= deadline) break;
        Sleep(20);
    }
    if (peer.process) {
        if (PostMessageW(peer.window, WM_CLOSE, 0, 0)) WaitForSingleObject(peer.process, 2000);
        CloseHandle(peer.process);
    }
    if (launched) {
        CloseHandle(launched);
        launched = NULL;
    }
}
