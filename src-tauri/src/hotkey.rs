use std::str::FromStr;

use tauri::AppHandle;
use tauri_plugin_global_shortcut::{GlobalShortcutExt, Modifiers, Shortcut, ShortcutState};

/// 校验快捷键字符串:能被解析,且含 Ctrl/Alt/Win 至少一个修饰键
/// (Shift 单独不算——不含系统修饰的组合会拦截正常打字)。
pub fn validate(shortcut: &str) -> Result<Shortcut, String> {
    let parsed =
        Shortcut::from_str(shortcut).map_err(|_| format!("无法识别的快捷键: {shortcut}"))?;
    let required = Modifiers::CONTROL | Modifiers::ALT | Modifiers::SUPER;
    if parsed.mods.intersects(required) {
        Ok(parsed)
    } else {
        Err(format!("快捷键需包含 Ctrl、Alt 或 Win 修饰键: {shortcut}"))
    }
}

/// 注册全局快捷键,按下时切换主面板
pub fn register(app: &AppHandle, shortcut: &str) -> Result<(), String> {
    app.global_shortcut()
        .on_shortcut(shortcut, |app, _shortcut, event| {
            // 仅按下时触发,松开的 Released 事件忽略,避免一次按键切换两次
            if event.state == ShortcutState::Pressed {
                crate::panel::toggle_main_window(app);
            }
        })
        .map_err(|err| err.to_string())
}

/// 注销全局快捷键;未注册过时视为成功(如启动时键位被占用的场景)
pub fn unregister(app: &AppHandle, shortcut: &str) -> Result<(), String> {
    match app.global_shortcut().unregister(shortcut) {
        Ok(()) => Ok(()),
        Err(err) => {
            log::warn!("注销快捷键 {shortcut} 失败(可能本就未注册): {err}");
            Ok(())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validate_accepts_modifier_combos() {
        assert!(validate("alt+space").is_ok());
        assert!(validate("ctrl+alt+v").is_ok());
        assert!(validate("super+shift+k").is_ok());
    }

    #[test]
    fn validate_rejects_missing_required_modifier() {
        assert!(validate("shift+a").is_err());
        assert!(validate("a").is_err());
    }

    #[test]
    fn validate_rejects_unparseable() {
        assert!(validate("ctrl+").is_err());
        assert!(validate("not+a+hotkey").is_err());
    }
}
