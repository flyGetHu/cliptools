use tauri::{
    menu::{Menu, MenuItem},
    tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent},
    AppHandle,
};

/// 创建常驻系统托盘:左键单击切换面板,右键菜单提供切换与退出。
/// 退出菜单是唯一的完全退出入口(点 X 只是隐藏到托盘)。
pub fn create(app: &AppHandle) -> tauri::Result<()> {
    let toggle_item =
        MenuItem::with_id(app, "toggle", "显示 / 隐藏 (Alt+Space)", true, None::<&str>)?;
    let quit_item = MenuItem::with_id(app, "quit", "退出 cliptools", true, None::<&str>)?;
    let menu = Menu::with_items(app, &[&toggle_item, &quit_item])?;

    let icon = app
        .default_window_icon()
        .expect("bundle.icons 已配置,默认图标不应缺失")
        .clone();
    TrayIconBuilder::with_id("main")
        .icon(icon)
        .tooltip("cliptools (Alt+Space)")
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| match event.id.as_ref() {
            "toggle" => crate::panel::toggle_main_window(app),
            "quit" => app.exit(0),
            _ => {}
        })
        .on_tray_icon_event(|tray, event| {
            if let TrayIconEvent::Click {
                button: MouseButton::Left,
                button_state: MouseButtonState::Up,
                ..
            } = event
            {
                crate::panel::toggle_main_window(tray.app_handle());
            }
        })
        .build(app)?;
    log::info!("系统托盘已创建");
    Ok(())
}
