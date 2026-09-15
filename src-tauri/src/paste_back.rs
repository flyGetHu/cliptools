//! 粘贴回原应用(设计文档 §2.4 / 一期 F4):面板隐藏 → 等焦点回到原应用 → 模拟 Ctrl+V。
//! P0 用固定时长等待(品类惯例 50–150ms,取上限加余量);前台窗口轮询精化待 macOS 适配时一并做。

use tauri::{AppHandle, Manager};

/// 面板隐藏到焦点回到原应用的等待时长
const FOCUS_SETTLE_MS: u64 = 180;

/// 把已写入剪贴板的内容粘贴回原应用:隐藏面板 → 等焦点稳定 → 模拟 Ctrl+V。
/// 调用方保证粘贴内容已先行写入剪贴板。
pub fn paste_to_previous_app(app: &AppHandle) -> Result<(), String> {
    // add_child 后主窗口按 Window 视图取(plugin::api 同类注释)
    let window = app
        .get_window("main")
        .ok_or_else(|| "主窗口不存在".to_string())?;
    window
        .hide()
        .map_err(|err| format!("隐藏面板失败: {err}"))?;
    std::thread::sleep(std::time::Duration::from_millis(FOCUS_SETTLE_MS));
    simulate_ctrl_v()
}

/// 模拟按下 Ctrl+V(平台键变体走扫描码路径,兼容只认物理按键的目标应用)
fn simulate_ctrl_v() -> Result<(), String> {
    use enigo::{Direction, Enigo, Key, Keyboard, Settings};
    let mut enigo =
        Enigo::new(&Settings::default()).map_err(|err| format!("按键模拟初始化失败: {err}"))?;
    enigo
        .key(Key::Control, Direction::Press)
        .map_err(|err| format!("按下 Ctrl 失败: {err}"))?;
    #[cfg(target_os = "windows")]
    let v_key = Key::V;
    #[cfg(not(target_os = "windows"))]
    let v_key = Key::Unicode('v');
    let result = enigo
        .key(v_key, Direction::Click)
        .and_then(|_| enigo.key(Key::Control, Direction::Release));
    result.map_err(|err| format!("模拟 Ctrl+V 失败: {err}"))
}
