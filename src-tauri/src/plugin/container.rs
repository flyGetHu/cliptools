//! 第一方插件 child webview 容器。顶部 64px 与 src/App.vue 的宿主栏保持一致。
use super::{protocol, registry::RegisteredPlugin};
use tauri::{AppHandle, LogicalPosition, LogicalSize, Manager, WebviewBuilder, WebviewUrl};

pub const LABEL_PREFIX: &str = "plugin:";
pub const EVENT_ENTER: &str = "plugin://enter";
pub const EVENT_QUERY: &str = "plugin://query";
pub const EVENT_LEAVE: &str = "plugin://leave";
pub const EVENT_KEY: &str = "plugin://key";
const AREA_Y: f64 = 64.0;

pub fn label_for(plugin_id: &str) -> String {
    format!("{}{}", LABEL_PREFIX, plugin_id.replace('.', "/"))
}

pub fn open(app: &AppHandle, plugin: &RegisteredPlugin) -> Result<(), String> {
    let label = label_for(&plugin.manifest.id);
    if let Some(existing) = app.get_webview(&label) {
        existing.show().map_err(|err| err.to_string())?;
        resize(app);
        return Ok(());
    }
    let window = app.get_window("main").ok_or("主窗口不存在")?;
    let size = window
        .inner_size()
        .map_err(|err| err.to_string())?
        .to_logical::<f64>(window.scale_factor().map_err(|err| err.to_string())?);
    let url = protocol::plugin_url(&plugin.manifest.id, &plugin.manifest.main)
        .and_then(|url| tauri::Url::parse(&url).ok())
        .ok_or("插件入口地址无效")?;
    window
        .add_child(
            WebviewBuilder::new(&label, WebviewUrl::External(url)),
            LogicalPosition::new(0.0, AREA_Y),
            LogicalSize::new(size.width, (size.height - AREA_Y).max(1.0)),
        )
        .map_err(|err| format!("创建插件 {} 失败: {err}", plugin.manifest.name))?;
    Ok(())
}

pub fn hide_others(app: &AppHandle, active_id: &str) {
    let active_label = label_for(active_id);
    for (label, webview) in app.webviews() {
        if label.starts_with(LABEL_PREFIX) && label != active_label {
            let _ = webview.hide();
        }
    }
}

pub fn hide_all(app: &AppHandle) {
    for (label, webview) in app.webviews() {
        if label.starts_with(LABEL_PREFIX) {
            let _ = webview.hide();
        }
    }
}

pub fn resize(app: &AppHandle) {
    let Some(window) = app.get_window("main") else {
        return;
    };
    let (Ok(size), Ok(scale)) = (window.inner_size(), window.scale_factor()) else {
        return;
    };
    let size = size.to_logical::<f64>(scale);
    for (label, webview) in app.webviews() {
        if label.starts_with(LABEL_PREFIX) {
            let _ = webview.set_position(LogicalPosition::new(0.0, AREA_Y));
            let _ = webview.set_size(LogicalSize::new(
                size.width,
                (size.height - AREA_Y).max(1.0),
            ));
        }
    }
}

pub fn plugin_id_of_label(label: &str) -> Option<String> {
    label
        .strip_prefix(LABEL_PREFIX)
        .map(|id| id.replace('/', "."))
}
