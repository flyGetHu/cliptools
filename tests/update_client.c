// The fixture doubles as the child process. Only the internal test path is injectable.
#ifndef _WIN32
#define _GNU_SOURCE
#include "../platform/update_posix.h"
static void pause_poll(void) { usleep(10000); }
static int launch(const char *path) {
    (void)launch_update_check;
    return start_update_check(path);
}
#else
#include "../platform/win/win_update.c"
#define poll_update_check ct_update_poll
#define stop_update_check ct_update_stop
static void pause_poll(void) { Sleep(10); }
static int launch(const char *path) {
    (void)path;
    wchar_t file[MAX_PATH];
    if (!GetModuleFileNameW(NULL, file, MAX_PATH)) return -1;
    return start_update_check(file, NULL);
}
#endif
#include <assert.h>
#include <stdio.h>

static int fixture(int argc, char **argv, const char *mode) {
    if (argc != 7 || strcmp(argv[1], "api") || strcmp(argv[2], "--hostname") ||
        strcmp(argv[3], "github.com") || strcmp(argv[4], "repos/flyGetHu/cliptools/releases/latest") ||
        strcmp(argv[5], "--jq") || strcmp(argv[6], CT_RELEASE_QUERY)) return 2;
    if (getenv("CLIPTOOLS_VAULT_TOKEN") || getenv("CLIPTOOLS_DATA_DIR") || getenv("GH_TOKEN") ||
        getenv("GITHUB_TOKEN") || !getenv("GH_PROMPT_DISABLED")) return 3;
    if (!strcmp(mode, "cancel")) for (;;) pause_poll();
    if (!strcmp(mode, "oversize")) puts("v1.2.34567890123456789012345678901234567890");
    else puts("v1.2.3");
    return !strcmp(mode, "failure");
}

int main(int argc, char **argv) {
    const char *mode = getenv("GH_CONFIG_DIR");
    assert(mode);
    if (argc > 1) return fixture(argc, argv, mode);
    uint8_t buf[32] = {0};
    int n = 0;
    assert(poll_update_check(buf, sizeof(buf)) < 0);
    assert(launch(argv[0]) == 1);
    assert(launch(argv[0]) < 0);
    if (!strcmp(mode, "cancel")) {
        assert(!poll_update_check(buf, sizeof(buf)));
        stop_update_check();
        assert(poll_update_check(buf, sizeof(buf)) < 0);
        assert(launch(argv[0]) == 1);
        stop_update_check();
    } else {
        for (int i = 0; i < 500 && !n; ++i) {
            n = poll_update_check(buf, sizeof(buf));
            if (!n) pause_poll();
        }
        if (!strcmp(mode, "success")) {
            assert((n == 7 || n == 8) && !memcmp(buf, "v1.2.3", 6));
        } else assert(n < 0);
    }
    stop_update_check();
    assert(poll_update_check(buf, sizeof(buf)) < 0);
    return 0;
}
