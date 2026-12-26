#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <wincred.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

enum { Create = 1, Unlock, Secret, ChooseFile, ChooseFolder, CreateVaultFile };
enum { ReadCredential = 1, WriteCredential, ForgetCredential };
enum { FirstValue = 100, ConfirmValue = 101 };

typedef struct { uint32_t kind; uint8_t *out; int cap; } Prompt;

static void control(HWND dialog, DWORD style, const wchar_t *type, const wchar_t *title,
                    int id, int left, int top, int width, int height) {
    RECT pos = {left, top, left + width, top + height};
    MapDialogRect(dialog, &pos);
    HWND h = CreateWindowExW(0, type, title, WS_CHILD | WS_VISIBLE | style,
                             pos.left, pos.top, pos.right - pos.left, pos.bottom - pos.top,
                             dialog, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
    if (id == FirstValue || id == ConfirmValue) SendMessageW(h, EM_SETLIMITTEXT, 4096, 0);
}

static INT_PTR CALLBACK prompt_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    Prompt *p = (Prompt *)GetWindowLongPtrW(h, DWLP_USER);
    if (msg == WM_INITDIALOG) {
        p = (Prompt *)l;
        SetWindowLongPtrW(h, DWLP_USER, l);
        SetWindowTextW(h, L"cliptools · 密钥");
        control(h, 0, L"STATIC", p->kind == Create ? L"主密码至少 10 个字符，请输入两次并另行保管。" :
                p->kind == Unlock ? L"输入主密码以解锁密钥库" : L"输入新的密钥值", 0, 10, 10, 235, 14);
        DWORD style = WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD | WS_BORDER;
        control(h, style, L"EDIT", L"", FirstValue, 10, 28, 230, 17);
        if (p->kind == Create) control(h, style, L"EDIT", L"", ConfirmValue, 10, 51, 230, 17);
        int y = p->kind == Create ? 78 : 55;
        control(h, WS_TABSTOP, L"BUTTON", L"取消", IDCANCEL, 116, y, 58, 18);
        control(h, WS_TABSTOP | BS_DEFPUSHBUTTON, L"BUTTON", L"确定", IDOK, 182, y, 58, 18);
        SetFocus(GetDlgItem(h, FirstValue));
        return FALSE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        EndDialog(h, 0);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDOK && p) {
        wchar_t value[4097] = {0}, again[4097] = {0};
        int len = GetDlgItemTextW(h, FirstValue, value, ARRAYSIZE(value));
        if (p->kind == Create) GetDlgItemTextW(h, ConfirmValue, again, ARRAYSIZE(again));
        int written = p->kind == Create && wcscmp(value, again) ? p->cap + 1 :
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, len, (char *)p->out, p->cap, NULL, NULL);
        SecureZeroMemory(value, sizeof value);
        SecureZeroMemory(again, sizeof again);
        EndDialog(h, written);
        return TRUE;
    }
    return FALSE;
}

uint64_t ct_vault_input(uint32_t kind, uint8_t *out, uint64_t cap) {
    if (!out || !cap || cap >= INT_MAX) return 0;
    HWND parent = GetActiveWindow();
    if (kind >= ChooseFile) {
        wchar_t path[32768] = {0};
        if (kind == ChooseFolder) {
            BROWSEINFOW browse = {0};
            browse.hwndOwner = parent;
            browse.lpszTitle = L"选择本机项目目录";
            browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
            if (!item) return 0;
            BOOL ok = SHGetPathFromIDListW(item, path);
            CoTaskMemFree(item);
            if (!ok) return 0;
        } else {
            OPENFILENAMEW picker = {0};
            picker.lStructSize = sizeof(picker);
            picker.hwndOwner = parent;
            picker.lpstrFile = path;
            picker.nMaxFile = ARRAYSIZE(path);
            picker.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (kind == CreateVaultFile) {
                wcscpy_s(path, ARRAYSIZE(path), L"secrets.kdbx");
                picker.lpstrDefExt = L"kdbx";
                if (!GetSaveFileNameW(&picker)) return 0;
            } else {
                picker.Flags |= OFN_FILEMUSTEXIST;
                if (!GetOpenFileNameW(&picker)) return 0;
            }
        }
        return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, (int)wcslen(path), (char *)out, (int)cap, NULL, NULL);
    }
    struct { DLGTEMPLATE body; WORD menu, cls, title; } t = {0};
    t.body.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_CENTER | DS_MODALFRAME;
    t.body.cx = 250;
    t.body.cy = kind == Create ? 106 : 83;
    Prompt p = {kind, out, (int)cap};
    INT_PTR result = DialogBoxIndirectParamW(GetModuleHandleW(NULL), &t.body, parent, prompt_proc, (LPARAM)&p);
    return result > 0 ? (uint64_t)result : 0;
}

uint64_t ct_vault_credential(uint32_t mode, const uint8_t *account, uint64_t n,
                             const uint8_t *value, uint64_t size, uint8_t *out, uint64_t cap) {
    wchar_t target[256] = L"cliptools/vault/";
    size_t used = wcslen(target);
    if (!account || !n || n >= 200 || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        (const char *)account, (int)n, target + used, (int)(ARRAYSIZE(target) - used - 1))) return 0;
    if (mode == ForgetCredential) return CredDeleteW(target, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    if (mode == WriteCredential && value && size && size <= CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        CREDENTIALW cred = {0};
        cred.TargetName = target;
        cred.Type = CRED_TYPE_GENERIC;
        cred.CredentialBlob = (LPBYTE)value;
        cred.CredentialBlobSize = (DWORD)size;
        cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
        return CredWriteW(&cred, 0);
    }
    PCREDENTIALW found;
    if (mode != ReadCredential || !CredReadW(target, CRED_TYPE_GENERIC, 0, &found)) return 0;
    DWORD count = found->CredentialBlobSize;
    if (count <= cap && out) memcpy(out, found->CredentialBlob, count);
    else count = 0;
    CredFree(found);
    return count;
}
