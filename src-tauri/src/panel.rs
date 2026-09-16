//! 面板窗口操作集中于此；插件内容与当前激活状态由 plugin::runtime 管理。
use tauri::{AppHandle, Manager};

pub fn hide(app: &AppHandle) -> Result<(), String> {
    app.get_window("main")
        .ok_or("主窗口不存在")?
        .hide()
        .map_err(|e| e.to_string())
}

/// Windows 的 child webview 会让 Tao 的键盘焦点标记变为 false；
/// 以系统前台窗口及其 owner 判断整个面板，包含原生下拉菜单。
pub fn has_focus(app: &AppHandle) -> Result<bool, String> {
    let window = app.get_window("main").ok_or("主窗口不存在")?;
    #[cfg(target_os = "windows")]
    {
        use windows_sys::Win32::UI::WindowsAndMessaging::{
            GetAncestor, GetForegroundWindow, GA_ROOTOWNER,
        };
        let hwnd = window.hwnd().map_err(|e| e.to_string())?.0;
        // 句柄来自 Tauri 与操作系统，仅查询，不接管所有权。
        let foreground = unsafe { GetForegroundWindow() };
        Ok(foreground == hwnd
            || (!foreground.is_null() && unsafe { GetAncestor(foreground, GA_ROOTOWNER) } == hwnd))
    }
    #[cfg(target_os = "macos")]
    {
        window.is_focused().map_err(|e| e.to_string())
    }
}

pub fn on_blur(app: &AppHandle) {
    let app = app.clone();
    tauri::async_runtime::spawn(async move {
        let _ = tauri::async_runtime::spawn_blocking(|| {
            std::thread::sleep(std::time::Duration::from_millis(120))
        })
        .await;
        if let Err(err) = crate::plugin::runtime::hide_if_unfocused(&app).await {
            log::warn!("失焦隐藏失败: {err}");
        }
    });
}

#[tauri::command]
pub async fn hide_panel(app: AppHandle) -> Result<(), String> {
    crate::plugin::runtime::hide_panel(&app).await
}

#[tauri::command]
pub async fn start_panel_drag(app: AppHandle) -> Result<(), String> {
    app.get_window("main")
        .ok_or("主窗口不存在")?
        .start_dragging()
        .map_err(|e| e.to_string())
}

pub fn show(app: &AppHandle, focus_label: &str) -> Result<(), String> {
    let window = app.get_window("main").ok_or("主窗口不存在")?;
    window.unminimize().map_err(|err| err.to_string())?;
    window.show().map_err(|err| err.to_string())?;
    window.set_focus().map_err(|err| err.to_string())?;
    if let Some(webview) = app.get_webview(focus_label) {
        webview.set_focus().map_err(|err| err.to_string())?;
    }
    Ok(())
}
