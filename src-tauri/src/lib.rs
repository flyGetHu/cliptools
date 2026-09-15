mod commands;
mod hotkey;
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
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                // 点 X = 隐藏到托盘;完全退出只走托盘菜单「退出 cliptools」
                api.prevent_close();
                let _ = window.hide();
            }
        })
        .setup(|app| {
            let data_dir = app.path().app_data_dir()?;
            std::fs::create_dir_all(&data_dir)?;
            let opened =
                store::Store::open(&data_dir).map_err(|err| format!("初始化存储失败: {err}"))?;
            let store = Arc::new(std::sync::Mutex::new(opened));
            let settings_store = Arc::new(settings::SettingsStore::open(&data_dir));
            let hotkey = settings_store.get()?.hotkey;
            app.manage(commands::AppState {
                store: store.clone(),
                settings: settings_store,
            });
            let registry = match plugin::protocol::plugins_base_dir(app.handle()) {
                Some(base) => plugin::registry::PluginRegistry::scan(&base),
                None => {
                    log::warn!("插件基目录不可用,插件体系以空注册表运行");
                    plugin::registry::PluginRegistry::default()
                }
            };
            app.manage(plugin::registry::PluginState { registry });
            watcher::spawn(app.handle().clone(), store);
            tray::create(app.handle())?;
            match hotkey::register(app.handle(), &hotkey) {
                Ok(()) => log::info!("全局快捷键 {hotkey} 注册成功"),
                Err(err) => {
                    log::error!("全局快捷键 {hotkey} 注册失败(可能被其他应用占用): {err}")
                }
            }
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            commands::list_history,
            commands::copy_entry,
            commands::paste_entry,
            commands::toggle_pin,
            commands::get_hotkey,
            commands::begin_hotkey_record,
            commands::commit_hotkey_record,
            commands::cancel_hotkey_record,
            plugin::api::plugin_api,
            plugin::api::list_plugins,
            plugin::api::open_plugin,
            plugin::api::hide_plugins,
            plugin::api::send_plugin_key
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
