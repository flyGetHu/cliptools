#include <windows.h>
#include <shellapi.h>
#include "../update.h"

#define WIDE_LITERAL(s) L##s
#define WIDE(s) WIDE_LITERAL(s)

uint64_t ct_update_version(uint8_t *out, uint64_t cap) {
    return copy_app_version(out, cap, CT_APP_VERSION);
}

uint32_t ct_update_open(void) {
    return (INT_PTR)ShellExecuteW(NULL, L"open", WIDE(CT_RELEASE_URL), NULL, NULL, SW_SHOWNORMAL) > 32;
}
