use crate::plugin::{
    registry::{PluginState, DEFAULT_PLUGIN_ID},
    runtime,
};
use tauri::{
    menu::{Menu, MenuItem},
    tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent},
    AppHandle, Manager,
};

pub fn create(app: &AppHandle) -> tauri::Result<()> {
    let menu = Menu::new(app)?;
    for plugin in app.state::<PluginState>().registry.list() {
        menu.append(&MenuItem::with_id(
            app,
            &plugin.manifest.id,
            &plugin.manifest.name,
            true,
            None::<&str>,
        )?)?;
    }
    menu.append(&MenuItem::with_id(
        app,
        "quit",
        "退出 cliptools",
        true,
        None::<&str>,
    )?)?;
    let icon = app.default_window_icon().expect("已配置应用图标").clone();
    TrayIconBuilder::with_id("main")
        .icon(icon)
        .tooltip("cliptools · 内置效率工具")
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| {
            let id = event.id.as_ref();
            if id == "quit" {
                app.exit(0);
            } else if app.state::<PluginState>().registry.get(id).is_some() {
                runtime::launch(app, id.into(), false);
            }
        })
        .on_tray_icon_event(|tray, event| {
            if matches!(
                event,
                TrayIconEvent::Click {
                    button: MouseButton::Left,
                    button_state: MouseButtonState::Up,
                    ..
                }
            ) {
                runtime::launch(tray.app_handle(), DEFAULT_PLUGIN_ID.into(), true);
            }
        })
        .build(app)?;
    Ok(())
}
