#pragma once
#include <stdint.h>
#include <string.h>

#define CT_APP_VERSION ""
#define CT_RELEASE_URL "https://github.com/flyGetHu/cliptools/releases/latest"

static inline uint64_t copy_app_version(uint8_t *out, uint64_t cap, const char *version) {
    size_t size = version ? strlen(version) : 0;
    if (!out || !size || size > cap) return 0;
    memcpy(out, version, size);
    return size;
}
