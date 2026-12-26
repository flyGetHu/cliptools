// GUI and stdio MCP processes can save the same library. Lock the directory's
// companion file, not the JSON being replaced by the atomic writer.
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <stdint.h>
#include <stdlib.h>

uint64_t ct_app_path(uint8_t *out, uint64_t cap) {
    wchar_t path[32768];
    DWORD n = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path) || !out || cap > INT_MAX) return 0;
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, (int)n, (char *)out, (int)cap, NULL, NULL);
}

static wchar_t *library_path(const uint8_t *s, uint64_t n) {
    if (!s || !n || n > INT_MAX) return NULL;
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)s, (int)n, NULL, 0);
    if (size <= 0) return NULL;
    wchar_t *path = calloc((size_t)size + 1, sizeof(*path));
    if (!path) return NULL;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)s, (int)n, path, size)) {
        free(path);
        return NULL;
    }
    return path;
}

uint64_t ct_library_lock(const uint8_t *s, uint64_t n) {
    wchar_t *path = library_path(s, n);
    if (!path) return 0;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    free(path);
    return h == INVALID_HANDLE_VALUE ? 0 : (uint64_t)(uintptr_t)h;
}

void ct_library_unlock(uint64_t handle) {
    CloseHandle((HANDLE)(uintptr_t)handle);
}

// A cheap change hint for the UI. Saves independently compare file contents.
uint64_t ct_library_stamp(const uint8_t *s, uint64_t n) {
    wchar_t *path = library_path(s, n);
    if (!path) return 0;
    WIN32_FILE_ATTRIBUTE_DATA data;
    BOOL found = GetFileAttributesExW(path, GetFileExInfoStandard, &data);
    free(path);
    if (!found) return 0;
    return ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
}

// Return the required buffer size including the terminator. No plaintext fallback.
uint64_t ct_library_protect(const uint8_t *data, uint64_t size, uint8_t *out, uint64_t cap) {
    if (size > MAXDWORD) return 0;
    DATA_BLOB input = {(DWORD)size, (BYTE *)data}, blob = {0};
    if (!CryptProtectData(&input, L"cliptools", NULL, NULL, NULL,
                          CRYPTPROTECT_UI_FORBIDDEN, &blob)) return 0;
    DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD need = 0;
    if (!CryptBinaryToStringA(blob.pbData, blob.cbData, flags, NULL, &need)) need = 0;
    if (need > 0 && need <= cap) {
        DWORD count = need;
        if (!CryptBinaryToStringA(blob.pbData, blob.cbData, flags, (char *)out, &count)) need = 0;
    }
    LocalFree(blob.pbData);
    return need;
}

uint64_t ct_library_unprotect(const uint8_t *data, uint64_t size, uint8_t *out, uint64_t cap) {
    if (!data || !size || size > MAXDWORD || size % 4 != 0) return 0;
    DATA_BLOB blob = {(DWORD)size, malloc((size_t)size)}, plain = {0};
    if (!blob.pbData) return 0;
    BOOL ok = CryptStringToBinaryA((const char *)data, (DWORD)size,
                                   CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
                                   blob.pbData, &blob.cbData, NULL, NULL)
           && CryptUnprotectData(&blob, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain);
    free(blob.pbData);
    if (!ok) return 0;
    uint64_t need = (uint64_t)plain.cbData + 1;
    if (need <= cap) {
        if (plain.cbData) memcpy(out, plain.pbData, plain.cbData);
        out[plain.cbData] = 0;
    }
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return need;
}
