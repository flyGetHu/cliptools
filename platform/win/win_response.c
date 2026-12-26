// The server never chooses a destination or supplies a file name.
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern HWND ct_panel_window(void);

enum { SAVE_JSON = 1, SAVE_TEXT, SAVE_BINARY };

static BOOL write_response(const wchar_t *path, const uint8_t *data, DWORD len) {
    const wchar_t *name = wcsrchr(path, L'\\');
    if (!name || !name[1] || wcschr(name, L':')) return FALSE;
    size_t prefix = (size_t)(name + 1 - path);
    GUID id;
    if (FAILED(CoCreateGuid(&id))) return FALSE;
    wchar_t *temp = malloc((prefix + 39) * sizeof(*temp));
    if (!temp) return FALSE;
    wmemcpy(temp, path, prefix);
    if (!StringFromGUID2(&id, temp + prefix, 39)) {
        free(temp);
        return FALSE;
    }
    HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ok = FALSE;
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        ok = (!len || (WriteFile(file, data, len, &written, NULL) && written == len)) &&
             FlushFileBuffers(file);
        if (!CloseHandle(file)) ok = FALSE;
        if (ok) ok = MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(temp);
    }
    free(temp);
    return ok;
}

int32_t ct_response_save(const uint8_t *data, uint64_t len) {
    if (len > INT_MAX || (len && !data)) return -1;
    HWND owner = ct_panel_window();
    if (!owner) return -1;
    wchar_t path[32768] = L"response";
    BOOL text = !len || (!memchr(data, 0, len) &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data, (int)len, NULL, 0));
    size_t first = 0;
    while (first < len && (data[first] == ' ' || data[first] == '\t' ||
                           data[first] == '\r' || data[first] == '\n')) first++;
    BOOL json = text && first < len && (data[first] == '{' || data[first] == '[');
    OPENFILENAMEW dialog = {
        .lStructSize = sizeof(dialog),
        .hwndOwner = owner,
        .lpstrTitle = L"响应另存为",
        .lpstrFilter = L"JSON (*.json)\0*.json\0文本 (*.txt)\0*.txt\0二进制 (*.bin)\0*.bin\0所有文件 (*.*)\0*.*\0",
        .nFilterIndex = json ? SAVE_JSON : text ? SAVE_TEXT : SAVE_BINARY,
        .lpstrFile = path,
        .nMaxFile = ARRAYSIZE(path),
        .lpstrDefExt = json ? L"json" : text ? L"txt" : L"bin",
        .Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                 OFN_NOREADONLYRETURN | OFN_DONTADDTORECENT
    };
    if (!GetSaveFileNameW(&dialog)) return CommDlgExtendedError() ? -1 : 0;
    return write_response(path, data, (DWORD)len) ? 1 : -1;
}
