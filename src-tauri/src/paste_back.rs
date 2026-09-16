//! 粘贴回原应用：面板隐藏 → 等焦点返回 → 模拟平台粘贴键。
//! P0 用固定时长等待(品类惯例 50–150ms,取上限加余量);前台窗口轮询精化待 macOS 适配时一并做。

use tauri::AppHandle;

/// 面板隐藏到焦点回到原应用的等待时长
const FOCUS_SETTLE_MS: u64 = 180;

/// 把已写入剪贴板的内容粘贴回原应用:隐藏面板 → 等焦点稳定 → 模拟 Ctrl+V。
/// 调用方保证粘贴内容已先行写入剪贴板。
pub async fn paste_to_previous_app(app: &AppHandle) -> Result<(), String> {
    crate::plugin::runtime::hide_panel(app).await?;
    tauri::async_runtime::spawn_blocking(|| {
        std::thread::sleep(std::time::Duration::from_millis(FOCUS_SETTLE_MS));
        simulate_ctrl_v()
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Windows 使用 Ctrl+V，macOS 使用 Command+V。
fn simulate_ctrl_v() -> Result<(), String> {
    use enigo::{Direction, Enigo, Key, Keyboard, Settings};
    let mut enigo = Enigo::new(&Settings::default()).map_err(|err| {
        #[cfg(target_os = "macos")]
        {
            format!("请在系统设置 → 隐私与安全性 → 辅助功能中允许 cliptools 后重试: {err}")
        }
        #[cfg(target_os = "windows")]
        {
            format!("按键模拟初始化失败: {err}")
        }
    })?;
    #[cfg(target_os = "macos")]
    let modifier = Key::Meta;
    #[cfg(target_os = "windows")]
    let modifier = Key::Control;
    enigo
        .key(modifier, Direction::Press)
        .map_err(|err| format!("按下粘贴修饰键失败: {err}"))?;
    #[cfg(target_os = "windows")]
    let v_key = Key::V;
    #[cfg(not(target_os = "windows"))]
    let v_key = Key::Unicode('v');
    let result = enigo.key(v_key, Direction::Click);
    // 即使 V 发送失败，也必须释放修饰键。
    let release = enigo.key(modifier, Direction::Release);
    result
        .and(release)
        .map_err(|err| format!("模拟粘贴失败: {err}"))
}
