//! 快捷键、托盘与宿主 UI 共用的激活入口；状态仅以 Rust 为准。
use super::{
    container,
    registry::{PluginState, DEFAULT_PLUGIN_ID},
};
use serde::Serialize;
use tauri::{AppHandle, Emitter, Manager};

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Activation {
    pub plugin_id: String,
    pub query: String,
    pub revision: u64,
}

#[derive(Default)]
pub struct RuntimeState(pub tauri::async_runtime::Mutex<Runtime>);

#[derive(Default)]
pub struct Runtime {
    active: Option<Activation>,
    revision: u64,
    presented: bool,
}

fn should_hide(toggle: bool, visible: bool, active_id: Option<&str>, target: &str) -> bool {
    toggle && visible && active_id == Some(target)
}

pub fn launch(app: &AppHandle, plugin_id: String, toggle: bool) {
    let app = app.clone();
    tauri::async_runtime::spawn(async move {
        if let Err(err) = activate(&app, &plugin_id, String::new(), toggle).await {
            log::error!("打开内置插件失败: {err}");
            let _ = app.emit_to("main", "plugin://error", err);
        }
    });
}

pub async fn initialize(app: &AppHandle) -> Result<Activation, String> {
    let state = app.state::<RuntimeState>();
    let mut runtime = state.0.lock().await;
    if let Some(active) = &runtime.active {
        return Ok(active.clone());
    }
    let plugins = app.state::<PluginState>();
    let default = plugins
        .registry
        .get(DEFAULT_PLUGIN_ID)
        .or_else(|| plugins.registry.list().next())
        .ok_or("内置功能不可用，请重新构建或安装应用")?;
    activate_locked(
        app,
        &mut runtime,
        &default.manifest.id,
        String::new(),
        false,
    )?
    .ok_or_else(|| "初始化插件失败".into())
}

pub async fn activate(
    app: &AppHandle,
    plugin_id: &str,
    query: String,
    toggle: bool,
) -> Result<Option<Activation>, String> {
    // 离开主线程并串行化，快速连续按不同快捷键不会交错创建或显示插件。
    let state = app.state::<RuntimeState>();
    let mut runtime = state.0.lock().await;
    activate_locked(app, &mut runtime, plugin_id, query, toggle)
}

fn activate_locked(
    app: &AppHandle,
    runtime: &mut Runtime,
    plugin_id: &str,
    query: String,
    toggle: bool,
) -> Result<Option<Activation>, String> {
    let plugins = app.state::<PluginState>();
    let plugin = plugins.registry.get(plugin_id).ok_or("内置插件不可用")?;
    let window = app.get_window("main").ok_or("主窗口不存在")?;
    let visible = window.is_visible().unwrap_or(false) && !window.is_minimized().unwrap_or(false);
    if should_hide(
        toggle,
        visible,
        runtime.active.as_ref().map(|a| a.plugin_id.as_str()),
        plugin_id,
    ) {
        suspend(app, runtime);
        crate::panel::hide(app)?;
        return Ok(None);
    }
    // 先创建成功再隐藏旧页面，避免打开失败留下空白面板。
    container::open(app, plugin)?;
    suspend(app, runtime);
    container::hide_others(app, plugin_id);
    runtime.revision += 1;
    let active = Activation {
        plugin_id: plugin_id.into(),
        query,
        revision: runtime.revision,
    };
    runtime.active = Some(active.clone());
    runtime.presented = true;
    app.emit_to("main", "plugin://activated", &active)
        .map_err(|err| err.to_string())?;
    app.emit_to(
        container::label_for(plugin_id),
        container::EVENT_ENTER,
        &active,
    )
    .map_err(|err| err.to_string())?;
    let focus_label = if plugin.manifest.search_placeholder.is_some() {
        "main".to_string()
    } else {
        container::label_for(plugin_id)
    };
    crate::panel::show(app, &focus_label)?;
    Ok(Some(active))
}

pub async fn hide_plugins(app: &AppHandle) {
    let state = app.state::<RuntimeState>();
    let mut runtime = state.0.lock().await;
    suspend(app, &mut runtime);
    runtime.active = None;
    container::hide_all(app);
}

pub async fn ready(app: &AppHandle, label: &str) -> Result<(), String> {
    let state = app.state::<RuntimeState>();
    let runtime = state.0.lock().await;
    if !runtime.presented {
        return Ok(());
    }
    if let Some(active) = &runtime.active {
        if container::label_for(&active.plugin_id) == label {
            app.emit_to(label, container::EVENT_ENTER, active)
                .map_err(|err| err.to_string())?;
        }
    }
    Ok(())
}

pub async fn query(app: &AppHandle, plugin_id: &str, query: String) -> Result<(), String> {
    let state = app.state::<RuntimeState>();
    let mut runtime = state.0.lock().await;
    if !runtime.presented {
        return Ok(());
    }
    if let Some(active) = &mut runtime.active {
        if active.plugin_id == plugin_id {
            active.query = query;
            app.emit_to(
                container::label_for(plugin_id),
                container::EVENT_QUERY,
                &*active,
            )
            .map_err(|err| err.to_string())?;
        }
    }
    Ok(())
}

pub async fn send_key(
    app: &AppHandle,
    plugin_id: &str,
    key: String,
    ctrl: bool,
) -> Result<(), String> {
    let state = app.state::<RuntimeState>();
    let runtime = state.0.lock().await;
    if !runtime.presented {
        return Ok(());
    }
    if let Some(active) = &runtime.active {
        if active.plugin_id == plugin_id {
            app.emit_to(
                container::label_for(plugin_id),
                container::EVENT_KEY,
                serde_json::json!({ "key": key, "ctrl": ctrl }),
            )
            .map_err(|err| err.to_string())?;
        }
    }
    Ok(())
}

fn suspend(app: &AppHandle, runtime: &mut Runtime) {
    if runtime.presented {
        if let Some(active) = &runtime.active {
            let _ = app.emit_to(
                container::label_for(&active.plugin_id),
                container::EVENT_LEAVE,
                (),
            );
        }
        runtime.presented = false;
    }
}

pub async fn hide_panel(app: &AppHandle) -> Result<(), String> {
    let state = app.state::<RuntimeState>();
    let mut runtime = state.0.lock().await;
    suspend(app, &mut runtime);
    crate::panel::hide(app)
}

pub async fn hide_if_unfocused(app: &AppHandle) -> Result<(), String> {
    let state = app.state::<RuntimeState>();
    let mut runtime = state.0.lock().await;
    let window = app.get_window("main").ok_or("主窗口不存在")?;
    // 再检查焦点，避免插件切换或原生下拉菜单产生的短暂失焦。
    if window.is_visible().unwrap_or(false) && !crate::panel::has_focus(app)? {
        let _ = crate::hotkey::cancel_record(app);
        suspend(app, &mut runtime);
        crate::panel::hide(app)?;
    }
    Ok(())
}

pub async fn focus_plugin(app: &AppHandle, plugin_id: &str) -> Result<(), String> {
    let state = app.state::<RuntimeState>();
    let runtime = state.0.lock().await;
    if !runtime.presented
        || runtime
            .active
            .as_ref()
            .is_none_or(|a| a.plugin_id != plugin_id)
    {
        return Err("功能已离开前台".into());
    }
    app.get_webview(&container::label_for(plugin_id))
        .ok_or("插件页面不存在")?
        .set_focus()
        .map_err(|e| e.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn same_plugin_toggles_but_another_plugin_switches() {
        assert!(should_hide(true, true, Some("clipboard"), "clipboard"));
        assert!(!should_hide(true, false, Some("clipboard"), "clipboard"));
        assert!(!should_hide(true, true, Some("json"), "clipboard"));
        assert!(!should_hide(true, true, None, "clipboard")); // 设置页
        assert!(!should_hide(false, true, Some("clipboard"), "clipboard"));
    }
}
