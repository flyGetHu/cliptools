use tauri::AppHandle;
use tauri_plugin_global_shortcut::{GlobalShortcutExt, ShortcutState};

/// 唤起/隐藏主面板的默认全局快捷键,自定义改键留给设置模块。
const MAIN_SHORTCUT: &str = "alt+space";

/// 注册主面板全局快捷键。
/// 键位被占用时只记录失败原因、不阻断启动,托盘仍可唤起面板。
pub fn register(app: &AppHandle) {
    let result = app
        .global_shortcut()
        .on_shortcut(MAIN_SHORTCUT, |app, _shortcut, event| {
            // 仅按下时触发,松开的 Released 事件忽略,避免一次按键切换两次
            if event.state == ShortcutState::Pressed {
                crate::panel::toggle_main_window(app);
            }
        });
    match result {
        Ok(()) => log::info!("全局快捷键 Alt+Space 注册成功"),
        Err(err) => {
            log::error!("全局快捷键 Alt+Space 注册失败(可能被其他应用占用): {err}");
        }
    }
}
