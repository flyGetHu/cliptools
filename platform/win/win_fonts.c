// Bundled JetBrains Mono (SIL OFL 1.1) embedded as PE resources by build-installer.ps1.
// Extracted once into the app data directory and registered privately, so the single
// executable stays self-contained and no machine-wide font installation is needed.
#include <windows.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FONT_REGULAR 101
#define FONT_BOLD 102
#define FONT_LICENSE 103
#define MAX_DIR 512

static int fonts_ready;

static const uint8_t *resource_bytes(int id, DWORD *size) {
    HMODULE module = GetModuleHandleW(NULL);
    HRSRC info = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!info) return NULL;
    HGLOBAL data = LoadResource(module, info);
    if (!data) return NULL;
    DWORD len = SizeofResource(module, info);
    if (!len) return NULL;
    const uint8_t *ptr = (const uint8_t *)LockResource(data);
    if (!ptr) return NULL;
    *size = len;
    return ptr;
}

static BOOL ensure_file(const wchar_t *path, const uint8_t *bytes, DWORD len) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size;
        BOOL same = GetFileSizeEx(file, &size) && size.QuadPart == len;
        if (same && len > 0) {
            uint8_t buf[4096];
            DWORD off = 0;
            while (off < len) {
                DWORD chunk = len - off < sizeof(buf) ? len - off : sizeof(buf);
                DWORD got = 0;
                if (!ReadFile(file, buf, chunk, &got, NULL) || got != chunk ||
                    memcmp(buf, bytes + off, chunk) != 0) {
                    same = FALSE;
                    break;
                }
                off += chunk;
            }
        }
        CloseHandle(file);
        if (same) return TRUE;
    }

    wchar_t tmp[MAX_PATH];
    if (swprintf_s(tmp, MAX_PATH, L"%ls.tmp", path) < 0) return FALSE;
    file = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    DWORD off = 0;
    BOOL ok = TRUE;
    while (off < len) {
        DWORD written = 0;
        if (!WriteFile(file, bytes + off, len - off, &written, NULL) || written == 0) {
            ok = FALSE;
            break;
        }
        off += written;
    }
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(tmp);
        return FALSE;
    }
    return MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

uint32_t ct_fonts_prepare(const uint8_t *dir, uint64_t len) {
    extern void ct_log_event(const uint8_t *name, uint64_t len);
#define FONT_LOG(name) ct_log_event((const uint8_t *)(name), sizeof(name) - 1u)
    if (fonts_ready) return 1;
    if (!dir || !len || len >= (MAX_DIR - 64) * 4) {
        FONT_LOG("fonts_badarg");
        return 0;
    }
    wchar_t root[MAX_DIR];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                    (const char *)dir, (int)len, root, MAX_DIR - 64);
    if (!count) {
        FONT_LOG("fonts_badutf8");
        return 0;
    }
    root[count] = 0;

    wchar_t fonts[MAX_DIR];
    if (swprintf_s(fonts, MAX_DIR, L"%ls\\fonts", root) < 0) return 0;
    int created = SHCreateDirectoryExW(NULL, fonts, NULL);
    if (created != ERROR_SUCCESS && created != ERROR_ALREADY_EXISTS) {
        FONT_LOG("fonts_baddir");
        return 0;
    }
    DWORD rlen = 0, blen = 0, llen = 0;
    const uint8_t *regular = resource_bytes(FONT_REGULAR, &rlen);
    const uint8_t *bold = resource_bytes(FONT_BOLD, &blen);
    const uint8_t *license = resource_bytes(FONT_LICENSE, &llen);
    if (!regular) { FONT_LOG("fonts_no_regular"); return 0; }
    if (!bold) { FONT_LOG("fonts_no_bold"); return 0; }
    if (!license) { FONT_LOG("fonts_no_license"); return 0; }

    wchar_t rp[MAX_DIR], bp[MAX_DIR], lp[MAX_DIR];
    if (swprintf_s(rp, MAX_DIR, L"%ls\\JetBrainsMono-Regular.ttf", fonts) < 0 ||
        swprintf_s(bp, MAX_DIR, L"%ls\\JetBrainsMono-Bold.ttf", fonts) < 0 ||
        swprintf_s(lp, MAX_DIR, L"%ls\\JetBrainsMono-OFL.txt", fonts) < 0) return 0;

    if (!ensure_file(rp, regular, rlen) || !ensure_file(bp, bold, blen) ||
        !ensure_file(lp, license, llen)) {
        FONT_LOG("fonts_write_fail");
        return 0;
    }

    AddFontResourceExW(rp, FR_PRIVATE, 0);
    AddFontResourceExW(bp, FR_PRIVATE, 0);
    fonts_ready = 1;
    FONT_LOG("fonts_ready");
    return 1;
}

// GDI/RichEdit fallback check; FR_PRIVATE fonts vanish automatically at process exit.
int ct_fonts_ready(void) {
    return fonts_ready;
}
