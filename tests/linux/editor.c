// Run with a disposable X11 display. No system clipboard or real documents.
#define CT_GTK
#include "../../platform/linux/linux_editor.c"
#include <assert.h>

#define STR(s) (const uint8_t *)(s), strlen(s)
static Window owner;
static int64_t shortcut;
static uint64_t modifiers;

uint64_t cliptools_xid(uint64_t) { return owner; }
float cliptools_scale(uint64_t) { return 1.f; }
uint64_t blood_ui_post_event(uint64_t handle, uint64_t kind, uint64_t mods, int64_t key, int64_t) {
    assert(handle == 1 && kind == 7);
    shortcut = key;
    modifiers = mods;
    return 1;
}

static void pump(void) {
    for (int i = 0; i < 8; ++i) {
        ct_editor_pump();
        usleep(10000);
    }
}

static void verify(uint32_t index, const char *expected) {
    uint8_t buf[2048];
    size_t n = strlen(expected);
    assert(ct_editor_read(index, NULL, 0) == n);
    assert(ct_editor_read(index, buf, sizeof buf) == n && !memcmp(buf, expected, n));
    assert(!ct_editor_dirty(index));
}

static void verify_scheme(uint32_t index, const char *name) {
    GtkSourceBuffer *buffer = GTK_SOURCE_BUFFER(panes[index].buffer);
    GtkSourceStyleScheme *scheme = gtk_source_buffer_get_style_scheme(buffer);
    assert(scheme && !strcmp(gtk_source_style_scheme_get_id(scheme), name));
    assert(gtk_source_style_scheme_get_style(scheme, "line-numbers"));
    assert(gtk_source_style_scheme_get_style(scheme, "json:keyname"));
    assert(gtk_source_style_scheme_get_style(scheme, "json:string"));
    assert(gtk_source_style_scheme_get_style(scheme, "json:float"));
    assert(gtk_source_style_scheme_get_style(scheme, "json:boolean"));
}

static void press(guint key, bool shift) {
    GdkEventKey e = {.keyval = key, .state = GDK_CONTROL_MASK | (shift ? GDK_SHIFT_MASK : 0)};
    assert(key_pressed(NULL, &e, &panes[BODY]));
}

static gboolean queued_edit(gpointer data) {
    gtk_text_buffer_set_text(panes[BODY].buffer, "hidden-secret edit", -1);
    press(GDK_KEY_Return, false);
    *(bool *)data = true;
    return G_SOURCE_REMOVE;
}

static gboolean cancel_picker(gpointer) {
    GList *windows = gtk_window_list_toplevels();
    bool found = false;
    for (GList *it = windows; it; it = it->next) {
        if (!GTK_IS_FILE_CHOOSER_DIALOG(it->data) || !gtk_widget_get_visible(it->data)) continue;
        gtk_dialog_response(GTK_DIALOG(it->data), GTK_RESPONSE_CANCEL);
        found = true;
        break;
    }
    g_list_free(windows);
    return !found;
}

static void files(void) {
    uint8_t name[64], data[64];
    g_timeout_add(100, cancel_picker, NULL);
    assert(ct_upload_pick(name, sizeof name, data, sizeof data) == 0);
    g_timeout_add(100, cancel_picker, NULL);
    assert(ct_response_save(STR("{}")) == 0);
    char *dir = g_dir_make_tmp("ct-editor-XXXXXX", NULL);
    assert(dir);
    char *path = g_build_filename(dir, "sample.bin", NULL);
    char *link = g_build_filename(dir, "link.bin", NULL);
    assert(g_file_set_contents(path, "a\0b", 3, NULL));
    assert(snapshot(path, name, sizeof name, data, sizeof data) == ((10LL << 32) | 3));
    assert(!memcmp(name, "sample.bin", 10) && !memcmp(data, "a\0b", 3));
    assert(snapshot(path, name, sizeof name, data, 1) == -2);
    assert(!symlink(path, link) && snapshot(link, name, sizeof name, data, sizeof data) == -1);
    unlink(link);
    unlink(path);
    rmdir(dir);
    g_free(dir);
    g_free(link);
    g_free(path);
}

int main(void) {
    Display *d = XOpenDisplay(NULL);
    assert(d);
    owner = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 720, 500, 0, 0, 0);
    XMapWindow(d, owner);
    XSync(d, FALSE);
    linux_editor_attach(1);
    assert(ready && !ct_editor_detached());
    assert(ct_editor_show(BODY, 40, 30, 640, 200, 1));
    ct_editor_set(BODY, 1, STR("第一行\r\nSecond"));
    pump();
    Pane *p = &panes[BODY];
    bool dispatched = false;
    g_idle_add(queued_edit, &dispatched);
    assert(!ct_editor_dirty(SECRET) && !ct_editor_dirty(BODY) && !dispatched);
    pump();
    assert(dispatched && ct_editor_dirty(BODY) && shortcut == 13 && modifiers == 1);
    verify(BODY, "hidden-secret edit");
    ct_editor_set(BODY, 1, STR("第一行\r\nSecond"));
    Window child = GDK_WINDOW_XID(gtk_widget_get_window(p->window)), parent_id, root, *children;
    unsigned count;
    assert(XQueryTree(d, child, &root, &parent_id, &children, &count) && parent_id == owner);
    XFree(children);
    assert(ct_editor_find(BODY, STR("SECOND")));
    assert(ct_editor_find(BODY, STR("第二")) == 0);
    assert(!gtk_text_buffer_get_has_selection(p->buffer));
    assert(ct_editor_find(BODY, STR("第一行")));
    GtkTextIter begin, second;
    gtk_text_buffer_get_start_iter(p->buffer, &begin);
    gtk_text_buffer_get_iter_at_offset(p->buffer, &second, 2);
    gtk_text_buffer_select_range(p->buffer, &second, &begin);
    assert(!ct_editor_find(BODY, STR("missing")) && gtk_text_buffer_get_has_selection(p->buffer));
    ct_editor_hide(BODY);
    assert(ct_editor_show(BODY, 20, 20, 500, 170, 1));
    pump();
    XWindowAttributes a;
    assert(XGetWindowAttributes(d, child, &a));
    assert(a.x == 20 && a.y == 20 && a.width == 500 && a.height == 170);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(p->buffer, &end);
    gtk_text_buffer_insert(p->buffer, &end, "!", -1);
    assert(ct_editor_dirty(BODY));
    verify(BODY, "第一行\nSecond!");
    press('z', false);
    verify(BODY, "第一行\nSecond");
    press('z', true);
    verify(BODY, "第一行\nSecond!");
    ct_editor_set(BODY, 0, STR("{\n  \"ok\": true\n}"));
    press('z', false);
    verify(BODY, "第一行\nSecond!");
    ct_editor_set(BODY, 1, STR("{}"));
    press('z', false);
    verify(BODY, "{}");
    gtk_text_buffer_set_text(p->buffer, "", 0);
    assert(ct_editor_dirty(BODY));
    verify(BODY, "");
    press(GDK_KEY_Return, false);
    assert(shortcut == 13 && modifiers == 1);
    press('w', false);
    assert(shortcut == 'w' && ct_editor_take_body_close() && !ct_editor_take_body_close());
    ct_editor_hide(BODY);
    assert(linux_editor_copy(STR("中文正文")));
    char *copy = gtk_clipboard_wait_for_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD));
    assert(copy && !strcmp(copy, "中文正文"));
    g_free(copy);
    assert(ct_editor_show(SECRET, 40, 30, 600, 22, 0));
    assert(!gtk_entry_get_visibility(GTK_ENTRY(panes[SECRET].view)));
    gtk_entry_set_text(GTK_ENTRY(panes[SECRET].view), "sample");
    assert(ct_editor_dirty(SECRET));
    verify(SECRET, "sample");
    ct_editor_hide(SECRET);
    assert(ct_editor_show(PREVIEW, 40, 250, 640, 200, 0));
    ct_editor_set(PREVIEW, 1, STR("响应正文\nHeader"));
    assert(!gtk_text_view_get_editable(GTK_TEXT_VIEW(panes[PREVIEW].view)));
    assert(ct_editor_find(PREVIEW, STR("header")));
    assert(ct_editor_find(PREVIEW, STR("header")));
    assert(ct_editor_previous(PREVIEW, STR("header")));
    ct_editor_position(PREVIEW, 1, 2);
    assert((uint32_t)ct_editor_position(PREVIEW, 0, 0) == 2);
    for (int i = 0; i < 3; ++i) {
        ct_editor_theme(i % 2);
        pump();
        const char *name = i % 2 ? "cliptools-dark" : "cliptools-light";
        verify_scheme(BODY, name);
        verify_scheme(PREVIEW, name);
        assert((uint32_t)ct_editor_position(PREVIEW, 0, 0) == 2);
        assert(!gtk_text_view_get_editable(GTK_TEXT_VIEW(panes[PREVIEW].view)));
        verify(PREVIEW, "响应正文\nHeader");
    }
    files();
    linux_editor_close();
    XDestroyWindow(d, owner);
    XCloseDisplay(d);
    puts("OK: explicit event pump, native embedding, resize, multiline, find, undo and reset, shortcuts, masking, read-only preview");
}
