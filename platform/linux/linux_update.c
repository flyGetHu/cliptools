#include "../update.h"
#ifdef CT_GTK
#include <gtk/gtk.h>
#endif

uint64_t ct_update_version(uint8_t *out, uint64_t cap) {
    return copy_app_version(out, cap, CT_APP_VERSION);
}

uint32_t ct_update_open(void) {
#ifdef CT_GTK
    return gtk_show_uri_on_window(NULL, CT_RELEASE_URL, GDK_CURRENT_TIME, NULL) ? 1 : 0;
#else
    return 0;
#endif
}
