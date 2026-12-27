#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../update_posix.h"
#ifdef CT_GTK
#include <gtk/gtk.h>
#endif

uint64_t ct_update_version(uint8_t *out, uint64_t cap) {
    return copy_app_version(out, cap, CT_APP_VERSION);
}

int32_t ct_update_start(void) { return launch_update_check(); }
int32_t ct_update_poll(uint8_t *out, uint64_t cap) { return poll_update_check(out, cap); }
void ct_update_stop(void) { stop_update_check(); }

uint32_t ct_update_open(void) {
#ifdef CT_GTK
    return gtk_show_uri_on_window(NULL, CT_RELEASE_URL, GDK_CURRENT_TIME, NULL) ? 1 : 0;
#else
    return 0;
#endif
}
