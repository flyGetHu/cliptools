#ifndef CLIPTOOLS_WIN_PANEL_H
#define CLIPTOOLS_WIN_PANEL_H

#include <windows.h>
#include <stdint.h>

void ct_panel_size_init(const uint8_t *dir, uint64_t len);
uint64_t ct_panel_size(void);
void ct_panel_reset_size(void);
void ct_panel_enable_resize(HWND panel);
void ct_panel_resize_msg(HWND panel, UINT msg, WPARAM wp, LPARAM lp);

const wchar_t *ct_workspace_init(uint64_t directory_key, uint32_t http_window);
BOOL ct_is_workspace(void);
void ct_workspace_bind(HWND panel);
void ct_workspace_reveal(HWND panel);
void ct_workspace_allow_foreground(void);
void ct_workspace_pump(BOOL activated);

#endif
