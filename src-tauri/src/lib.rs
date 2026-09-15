mod commands;
mod hotkey;
mod panel;
mod store;
mod tray;
mod types;
mod watcher;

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
            let store = std::sync::Arc::new(std::sync::Mutex::new(opened));
            app.manage(commands::AppState {
                store: store.clone(),
            });
            watcher::spawn(app.handle().clone(), store);
            tray::create(app.handle())?;
            hotkey::register(app.handle());
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            commands::list_history,
            commands::copy_entry,
            commands::toggle_pin
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
