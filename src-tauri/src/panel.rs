use tauri::{AppHandle, Manager};

/// 主面板窗口 label(tauri.conf.json 中未显式指定时的默认值)。
const MAIN_WINDOW: &str = "main";

/// 切换主面板:可见则隐藏,否则唤起并聚焦。
/// 全局快捷键与托盘左键共用的唯一入口。
pub fn toggle_main_window(app: &AppHandle) {
    let Some(window) = app.get_webview_window(MAIN_WINDOW) else {
        log::warn!("主窗口 {MAIN_WINDOW} 不存在,无法切换显示状态");
        return;
    };
    // Windows 上最小化的窗口 is_visible 仍返回 true,按不可见处理,切换时还原
    let visible = window.is_visible().unwrap_or(false) && !window.is_minimized().unwrap_or(false);
    if visible {
        if let Err(err) = window.hide() {
            log::error!("隐藏主面板失败: {err}");
        }
        return;
    }
    if let Err(err) = window.unminimize() {
        log::error!("还原主面板失败: {err}");
    }
    if let Err(err) = window.show() {
        log::error!("显示主面板失败: {err}");
        return;
    }
    if let Err(err) = window.set_focus() {
        log::error!("聚焦主面板失败: {err}");
    }
}
