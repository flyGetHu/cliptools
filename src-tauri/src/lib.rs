mod commands;
mod hotkey;
mod http_tool;
mod json_tool;
mod panel;
mod paste_back;
mod plugin;
mod settings;
mod store;
mod tray;
mod types;
mod watcher;

use std::sync::Arc;

use tauri::Manager;

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .plugin(
            tauri_plugin_log::Builder::new()
                .level(log::LevelFilter::Info)
                .targets(vec![
                    tauri_plugin_log::Target::new(tauri_plugin_log::TargetKind::Stdout),
                    tauri_plugin_log::Target::new(tauri_plugin_log::TargetKind::LogDir {
                        file_name: Some("cliptools".into()),
                    }),
                ])
                .build(),
        )
        .plugin(tauri_plugin_global_shortcut::Builder::new().build())
        .register_uri_scheme_protocol(plugin::protocol::PLUGIN_SCHEME, plugin::protocol::handle)
        .on_window_event(|window, event| {
            if matches!(event, tauri::WindowEvent::Resized(_)) {
                let app = window.app_handle().clone();
                tauri::async_runtime::spawn(async move {
                    plugin::container::resize(&app);
                });
            }
            if matches!(event, tauri::WindowEvent::Focused(false)) {
                let app = window.app_handle().clone();
                panel::on_blur(&app);
            }
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                // 点 X = 隐藏到托盘;完全退出只走托盘菜单「退出 cliptools」
                api.prevent_close();
                let app = window.app_handle().clone();
                tauri::async_runtime::spawn(async move {
                    let _ = plugin::runtime::hide_panel(&app).await;
                });
            }
        })
        .setup(|app| {
            let data_dir = app.path().app_data_dir()?;
            std::fs::create_dir_all(&data_dir)?;
            let opened =
                store::Store::open(&data_dir).map_err(|err| format!("初始化存储失败: {err}"))?;
            let store = Arc::new(std::sync::Mutex::new(opened));
            let settings_store = Arc::new(settings::SettingsStore::open(&data_dir));

            app.manage(commands::AppState {
                store: store.clone(),
                settings: settings_store,
            });
            let registry = match plugin::protocol::plugins_base_dir(app.handle()) {
                Some(base) => plugin::registry::PluginRegistry::load_builtins(&base),
                None => {
                    log::warn!("插件基目录不可用,插件体系以空注册表运行");
                    plugin::registry::PluginRegistry::default()
                }
            };
            app.manage(plugin::registry::PluginState { registry });
            app.manage(plugin::runtime::RuntimeState::default());
            app.manage(plugin::storage::PluginStorage::new(
                data_dir.join("plugin-data"),
            ));
            app.manage(hotkey::HotkeyState::default());
            app.manage(http_tool::HttpState::default());
            watcher::spawn(app.handle().clone(), store);
            tray::create(app.handle())?;
            hotkey::initialize(app.handle())?;
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            panel::hide_panel,
            panel::start_panel_drag,
            commands::list_history,
            commands::history_page,
            commands::history_detail,
            commands::delete_entry,
            commands::clear_history,
            commands::copy_entry,
            commands::paste_entry,
            commands::toggle_pin,
            commands::get_hotkeys,
            commands::get_clipboard_paste_gesture,
            commands::set_clipboard_paste_gesture,
            commands::begin_hotkey_record,
            commands::commit_hotkey_record,
            commands::cancel_hotkey_record,
            plugin::api::plugin_api,
            plugin::api::list_plugins,
            plugin::api::open_plugin,
            plugin::api::initialize_plugins,
            plugin::api::query_plugin,
            plugin::api::plugin_ready,
            plugin::api::hide_plugins,
            plugin::api::send_plugin_key
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
