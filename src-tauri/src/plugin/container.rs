//! 插件 webview 容器:child webview 的创建/显隐/销毁与生命周期事件。
//! 布局约定:宿主 UI 占面板顶部(输入框区),插件区从 y=54 开始。

use serde_json::json;
use tauri::{
    AppHandle, Emitter, LogicalPosition, LogicalSize, Manager, WebviewBuilder, WebviewUrl,
};

use crate::plugin::protocol;
use crate::plugin::registry::RegisteredPlugin;

pub const LABEL_PREFIX: &str = "plugin:";

/// 生命周期事件名(emit 到插件 webview 自身)
pub const EVENT_ENTER: &str = "plugin://enter";
pub const EVENT_EXIT: &str = "plugin://exit";
/// 宿主输入框转发给插件页面的按键事件
pub const EVENT_KEY: &str = "plugin://key";

/// 插件区在主窗口内的位置(y 从输入框区之下开始)与尺寸。
/// 数值须与 tauri.conf.json 的窗口 width/height(460×640)联动:改窗口尺寸时同步改这里
pub const AREA_X: f64 = 0.0;
pub const AREA_Y: f64 = 54.0;
pub const PANEL_WIDTH: f64 = 460.0;
pub const PANEL_HEIGHT: f64 = 586.0;

/// 注入到每个插件页面的 API 骨架:插件不依赖任何 npm 包即可调用。
/// 与 @cliptools/api SDK(P1)的运行时实现保持同一形态。
const INIT_SCRIPT: &str = r#"
window.__cliptools = {
  invoke: (domain, method, args) =>
    window.__TAURI_INTERNALS__.invoke("plugin_api", { domain, method, args: args || {} }),
};
"#;

/// webview label 规则:tauri 仅允许字母数字与 `- / : _`,不含 `.`;
/// 插件 id(反向域名,含 `.`)映射为 `/`(id 字符集不含 `/`,可逆无歧义)
pub fn label_for(plugin_id: &str) -> String {
    format!("{}{}", LABEL_PREFIX, plugin_id.replace('.', "/"))
}

/// 打开(或唤起)插件 webview,并发送进入事件
pub fn open(
    app: &AppHandle,
    plugin: &RegisteredPlugin,
    enter_payload: serde_json::Value,
) -> Result<(), String> {
    let label = label_for(&plugin.manifest.id);
    if let Some(existing) = app.get_webview(&label) {
        existing
            .show()
            .map_err(|err| format!("显示插件 {} 失败: {err}", plugin.manifest.id))?;
        emit_enter(app, &label, enter_payload);
        return Ok(());
    }

    let window = app
        .get_window("main")
        .ok_or_else(|| "主窗口不存在".to_string())?;
    let url = protocol::plugin_url(&plugin.manifest.id, &plugin.manifest.main)
        .and_then(|url| tauri::Url::parse(&url).ok())
        .ok_or_else(|| {
            format!(
                "插件 {} 入口地址构造失败: {}",
                plugin.manifest.id, plugin.manifest.main
            )
        })?;
    let builder = WebviewBuilder::new(&label, WebviewUrl::External(url))
        .initialization_script(INIT_SCRIPT)
        // 新建页面有加载过程,进入事件在加载完成时发,避免早于插件脚本就绪
        .on_page_load({
            let app = app.clone();
            move |webview, load| {
                if matches!(load.event(), tauri::webview::PageLoadEvent::Finished) {
                    emit_enter(&app, webview.label(), enter_payload.clone());
                }
            }
        });
    window
        .add_child(
            builder,
            LogicalPosition::new(AREA_X, AREA_Y),
            LogicalSize::new(PANEL_WIDTH, PANEL_HEIGHT),
        )
        .map_err(|err| format!("创建插件 {} webview 失败: {err}", plugin.manifest.id))?;
    log::info!("插件 {} webview 已创建", plugin.manifest.id);
    Ok(())
}

/// 关闭插件 webview 并发送退出事件(keepalive 场景由宿主改调 hide)
pub fn close(app: &AppHandle, plugin_id: &str) -> Result<(), String> {
    let label = label_for(plugin_id);
    let webview = app
        .get_webview(&label)
        .ok_or_else(|| format!("插件 {plugin_id} 未在运行"))?;
    if let Err(err) = app.emit_to(label.as_str(), EVENT_EXIT, json!({})) {
        log::warn!("发送退出事件到 {label} 失败: {err}");
    }
    webview
        .close()
        .map_err(|err| format!("关闭插件 {plugin_id} 失败: {err}"))
}

/// 隐藏当前所有插件 webview(宿主切回输入框态/切换插件时用)
pub fn hide_all(app: &AppHandle) {
    for (label, webview) in app.webviews() {
        if let Some(plugin_id) = label.strip_prefix(LABEL_PREFIX) {
            if let Err(err) = webview.hide() {
                log::warn!("隐藏插件 {plugin_id} 失败: {err}");
            }
        }
    }
}

/// 从 webview label 反解插件 id;非插件 webview 返回 None
pub fn plugin_id_of_label(label: &str) -> Option<String> {
    label
        .strip_prefix(LABEL_PREFIX)
        .map(|id| id.replace('/', "."))
}

fn emit_enter(app: &AppHandle, label: &str, payload: serde_json::Value) {
    if let Err(err) = app.emit_to(label, EVENT_ENTER, payload) {
        log::warn!("发送进入事件到 {label} 失败: {err}");
    }
}
