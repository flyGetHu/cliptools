// Blood's headless checks and --mcp builds have no GTK or display dependency.
// The desktop build selects the GTK implementation in linux_editor.c.
void linux_editor_attach(uint64_t) {}
void linux_editor_close(void) {}
uint32_t ct_editor_detached(void) { return 0; }
int64_t ct_upload_pick(uint8_t *, uint64_t, uint8_t *, uint64_t) { return -1; }
int32_t ct_response_save(const uint8_t *, uint64_t) { return -1; }
void ct_editor_reading(uint32_t) { }
void ct_editor_hide(uint32_t) { }
uint32_t ct_editor_show(uint32_t, float, float, float, float, uint32_t) { return 0; }
uint32_t ct_editor_take_body_close(void) { return 0; }
void ct_editor_pump(void) {}
uint32_t ct_editor_dirty(uint32_t) { return 0; }
uint64_t ct_editor_read(uint32_t, uint8_t *, uint64_t) { return 0; }
void ct_editor_set(uint32_t, uint32_t, const uint8_t *, uint64_t) { }
void ct_editor_diff_marks(const uint8_t *, uint64_t) { }
void ct_editor_reveal(uint32_t, const uint8_t *, uint64_t) { }
void ct_editor_error(uint32_t, const uint8_t *, uint64_t) { }
uint64_t ct_editor_position(uint32_t, uint32_t, uint64_t) { return 0; }
uint32_t ct_editor_previous(uint32_t, const uint8_t *, uint64_t) { return 0; }
uint32_t ct_editor_find(uint32_t, const uint8_t *, uint64_t) { return 0; }
void ct_editor_theme(uint32_t) { }

void ct_editor_json(uint32_t) { }
