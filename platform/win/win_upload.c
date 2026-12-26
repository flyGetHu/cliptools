// The only source of a path is the native picker. Return a basename and a
// snapshot, so a later send cannot reopen a changed file or a path from a draft.
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <stdint.h>
#include <limits.h>
#include <wchar.h>

extern HWND ct_panel_window(void);

enum { PICK_CANCELLED = 0, PICK_FAILED = -1, PICK_TOO_LARGE = -2 };

static int64_t snapshot(const wchar_t *path, uint8_t *name, int name_cap, uint8_t *data, uint64_t cap) {
    const wchar_t *base = wcsrchr(path, L'\\');
    if (!base || !base[1] || wcschr(base, L':')) return PICK_FAILED;
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, base + 1, (int)wcslen(base + 1),
                                    (char *)name, name_cap, NULL, NULL);
    if (!bytes) return PICK_FAILED;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return PICK_FAILED;
    LARGE_INTEGER size;
    int64_t result = PICK_FAILED;
    if (GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) && size.QuadPart >= 0) {
        DWORD got = 0;
        if ((uint64_t)size.QuadPart > cap) result = PICK_TOO_LARGE;
        else if (ReadFile(file, data, size.LowPart, &got, NULL) && got == size.LowPart)
            result = ((int64_t)bytes << 32) | got;
    }
    CloseHandle(file);
    return result;
}

int64_t ct_upload_pick(uint8_t *name, uint64_t name_cap, uint8_t *data, uint64_t cap) {
    HWND owner = ct_panel_window();
    if (!owner || !name || !name_cap || name_cap > INT_MAX || !data || cap > MAXDWORD)
        return PICK_FAILED;
    wchar_t path[32768] = {0};
    OPENFILENAMEW dialog = {
        .lStructSize = sizeof(dialog),
        .hwndOwner = owner,
        .lpstrTitle = L"选择要上传的文件",
        .lpstrFilter = L"所有文件 (*.*)\0*.*\0",
        .lpstrFile = path,
        .nMaxFile = ARRAYSIZE(path),
        .Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                 OFN_NOCHANGEDIR | OFN_DONTADDTORECENT
    };
    if (!GetOpenFileNameW(&dialog)) return CommDlgExtendedError() ? PICK_FAILED : PICK_CANCELLED;
    return snapshot(path, name, (int)name_cap, data, cap);
}

uint32_t ct_upload_boundary(uint8_t *out, uint64_t cap) {
    GUID id;
    if (!out || cap < 2 * sizeof(id) || FAILED(CoCreateGuid(&id))) return 0;
    const uint8_t *bytes = (const uint8_t *)&id;
    const char *hex = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(id); ++i) {
        out[2 * i] = hex[bytes[i] >> 4];
        out[2 * i + 1] = hex[bytes[i] & 15];
    }
    return 2 * sizeof(id);
}
