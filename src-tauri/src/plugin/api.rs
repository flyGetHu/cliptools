//! plugin_api:插件能力调用的唯一入口。按「调用方 webview label → 插件 → manifest 权限」
//! 逐级校验后分发(spike 结论:Tauri ACL 对 local origin 的自有 command 不设防,
//! 插件权限必须由这一层业务鉴权兜底)。

use std::path::PathBuf;

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager, State, Webview};

use crate::plugin::container;
use crate::plugin::manifest::permission;
use crate::plugin::registry::PluginState;

/// 文本预览截断长度,沿用列表通道 500 字符的既有约定(f038c33)
const PREVIEW_LIMIT: usize = 500;

/// async:域内含窗口操作(panel.hide / closeSelf),同 open_plugin 需离开主线程
#[tauri::command]
pub async fn plugin_api(
    app: AppHandle,
    webview: Webview,
    state: State<'_, PluginState>,
    domain: String,
    method: String,
    args: Value,
) -> Result<Value, String> {
    let plugin_id = container::plugin_id_of_label(webview.label())
        .ok_or_else(|| format!("调用方 {} 不是插件 webview", webview.label()))?;
    let plugin = state
        .registry
        .get(&plugin_id)
        .ok_or_else(|| format!("插件 {plugin_id} 未注册"))?;
    dispatch(
        &app,
        &plugin_id,
        plugin.manifest.permissions.as_slice(),
        &domain,
        &method,
        args,
    )
}

// ---- 宿主(主 webview)调用的运行时接口 ----

#[derive(serde::Serialize)]
pub struct PluginKeywordInfo {
    pub command: String,
    pub description: Option<String>,
}

#[derive(serde::Serialize)]
pub struct PluginInfo {
    pub id: String,
    pub name: String,
    pub persistent: bool,
    pub keywords: Vec<PluginKeywordInfo>,
}

#[tauri::command]
pub fn list_plugins(state: State<'_, PluginState>) -> Result<Vec<PluginInfo>, String> {
    Ok(state
        .registry
        .list()
        .map(|plugin| PluginInfo {
            id: plugin.manifest.id.clone(),
            name: plugin.manifest.name.clone(),
            persistent: plugin.manifest.persistent,
            keywords: plugin
                .manifest
                .keywords
                .iter()
                .map(|kw| PluginKeywordInfo {
                    command: kw.command.clone(),
                    description: kw.description.clone(),
                })
                .collect(),
        })
        .collect())
}

/// 打开插件并把 query 以 plugin://enter 事件送达;其余插件 webview 隐藏。
/// async:webview 创建必须离开主线程,主线程内同步 add_child 会死锁(spike 后踩坑)
#[tauri::command]
pub async fn open_plugin(
    app: AppHandle,
    state: State<'_, PluginState>,
    plugin_id: String,
    query: String,
) -> Result<(), String> {
    let plugin = state
        .registry
        .get(&plugin_id)
        .ok_or_else(|| format!("插件 {plugin_id} 未注册"))?;
    container::hide_all(&app);
    container::open(&app, plugin, json!({ "query": query }))
}

/// 隐藏全部插件 webview(宿主切到设置等自有视图时用;恢复走 open_plugin)。
/// async:webview 操作必须离开主线程,同 open_plugin
#[tauri::command]
pub async fn hide_plugins(app: AppHandle) -> Result<(), String> {
    container::hide_all(&app);
    Ok(())
}

/// 宿主输入框的导航/动作键转发给插件页面(发给全部插件,隐藏页面无副作用)
#[tauri::command]
pub async fn send_plugin_key(app: AppHandle, key: String, ctrl: bool) -> Result<(), String> {
    for (label, _) in app.webviews() {
        if label.starts_with(container::LABEL_PREFIX) {
            app.emit_to(
                label.as_str(),
                container::EVENT_KEY,
                json!({ "key": key, "ctrl": ctrl }),
            )
            .map_err(|err| format!("转发按键到 {label} 失败: {err}"))?;
        }
    }
    Ok(())
}

/// 权限校验(纯函数,便于单测):未声明即拒绝,错误信息带上插件 id 与所需权限
fn ensure_permission(
    plugin_id: &str,
    permissions: &[String],
    required: &str,
) -> Result<(), String> {
    if permissions.iter().any(|p| p == required) {
        Ok(())
    } else {
        Err(format!(
            "插件 {plugin_id} 未声明权限 {required}(manifest.permissions 中不存在)"
        ))
    }
}

fn dispatch(
    app: &AppHandle,
    plugin_id: &str,
    permissions: &[String],
    domain: &str,
    method: &str,
    args: Value,
) -> Result<Value, String> {
    match (domain, method) {
        // ---- 免权限:插件自身生命周期与面板本体 ----
        ("lifecycle", "closeSelf") => {
            container::close(app, plugin_id)?;
            Ok(Value::Null)
        }
        ("panel", "hide") => {
            // add_child 之后主窗口变为「窗口 + 多 webview」结构,get_webview_window
            // 的合并视图失效(spike 后实测返回 None),按 Window 视图取
            app.get_window("main")
                .ok_or_else(|| "主窗口不存在".to_string())?
                .hide()
                .map_err(|err| format!("隐藏面板失败: {err}"))?;
            Ok(Value::Null)
        }

        // ---- clipboard ----
        ("clipboard", "read") => {
            // 仅 clipboard:read;「event 或 read」的宽门属于按句柄取内容的
            // content 域(设计 §4,P2 实现),不得放宽当前剪贴板读取
            ensure_permission(plugin_id, permissions, permission::CLIPBOARD_READ)?;
            read_clipboard_preview()
        }
        ("clipboard", "write") => {
            ensure_permission(plugin_id, permissions, permission::CLIPBOARD_WRITE)?;
            let text = args
                .get("text")
                .and_then(Value::as_str)
                .filter(|text| !text.is_empty())
                .ok_or_else(|| "clipboard.write 需要 args.text".to_string())?;
            write_clipboard_text(text)
        }

        // ---- storage(插件隔离 KV,单文件 JSON)----
        ("storage", "get") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            let key = required_key(&args)?;
            let kv = load_kv(app, plugin_id)?;
            Ok(kv.get(&key).cloned().unwrap_or(Value::Null))
        }
        ("storage", "set") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            let key = required_key(&args)?;
            let value = args.get("value").cloned().unwrap_or(Value::Null);
            let mut kv = load_kv(app, plugin_id)?;
            kv.insert(key, value);
            save_kv(app, plugin_id, &kv)?;
            Ok(Value::Null)
        }
        ("storage", "remove") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            let key = required_key(&args)?;
            let mut kv = load_kv(app, plugin_id)?;
            kv.remove(&key);
            save_kv(app, plugin_id, &kv)?;
            Ok(Value::Null)
        }
        ("storage", "keys") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            let kv = load_kv(app, plugin_id)?;
            Ok(json!(kv.keys().collect::<Vec<_>>()))
        }

        _ => Err(format!("未知 API {domain}.{method}")),
    }
}

fn required_key(args: &Value) -> Result<String, String> {
    args.get("key")
        .and_then(Value::as_str)
        .filter(|key| !key.trim().is_empty())
        .map(str::to_string)
        .ok_or_else(|| "缺少参数 key".to_string())
}

/// 读当前剪贴板纯文本,默认截断预览;大内容按需拉取由 content 域承接(P2)
fn read_clipboard_preview() -> Result<Value, String> {
    use clipboard_rs::{Clipboard, ClipboardContext};
    let ctx = ClipboardContext::new().map_err(|err| format!("打开剪贴板失败: {err}"))?;
    let text = ctx
        .get_text()
        .map_err(|err| format!("读取剪贴板失败: {err}"))?;
    let preview: String = text.chars().take(PREVIEW_LIMIT).collect();
    Ok(json!({
        "text": preview,
        "truncated": text.chars().count() > PREVIEW_LIMIT,
    }))
}

fn write_clipboard_text(text: &str) -> Result<Value, String> {
    use clipboard_rs::{Clipboard, ClipboardContext};
    let ctx = ClipboardContext::new().map_err(|err| format!("打开剪贴板失败: {err}"))?;
    ctx.set_text(text.to_string())
        .map_err(|err| format!("写剪贴板失败: {err}"))?;
    Ok(Value::Null)
}

fn kv_path(app: &AppHandle, plugin_id: &str) -> Result<PathBuf, String> {
    let dir = app
        .path()
        .app_data_dir()
        .map_err(|err| format!("定位数据目录失败: {err}"))?
        .join("plugin-data");
    std::fs::create_dir_all(&dir).map_err(|err| format!("创建插件数据目录失败: {err}"))?;
    Ok(dir.join(format!("{plugin_id}.json")))
}

fn load_kv(app: &AppHandle, plugin_id: &str) -> Result<serde_json::Map<String, Value>, String> {
    let path = kv_path(app, plugin_id)?;
    if !path.exists() {
        return Ok(serde_json::Map::new());
    }
    let content =
        std::fs::read_to_string(&path).map_err(|err| format!("读取插件存储失败: {err}"))?;
    serde_json::from_str(&content).map_err(|err| format!("插件存储损坏: {err}"))
}

/// 插件 KV 存储配额(设计 §4:默认 50MB);超额写入直接拒绝,清理策略 P2 随 content 域实现
const STORAGE_QUOTA_BYTES: usize = 50 * 1024 * 1024;

fn save_kv(
    app: &AppHandle,
    plugin_id: &str,
    kv: &serde_json::Map<String, Value>,
) -> Result<(), String> {
    let path = kv_path(app, plugin_id)?;
    let content = serde_json::to_string(kv).map_err(|err| format!("序列化插件存储失败: {err}"))?;
    if content.len() > STORAGE_QUOTA_BYTES {
        return Err(format!(
            "插件 {plugin_id} 存储超出配额({} 字节 > {STORAGE_QUOTA_BYTES}),请先清理",
            content.len()
        ));
    }
    std::fs::write(&path, content).map_err(|err| format!("写入插件存储失败: {err}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn perms(list: &[&str]) -> Vec<String> {
        list.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn ensure_permission_rejects_undeclared() {
        let perms = perms(&[permission::STORAGE]);
        let err = ensure_permission("a.b", &perms, permission::CLIPBOARD_READ).unwrap_err();
        assert!(err.contains("a.b"));
        assert!(err.contains(permission::CLIPBOARD_READ));
        assert!(ensure_permission("a.b", &perms, permission::STORAGE).is_ok());
    }
}
