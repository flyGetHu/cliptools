//! plugin_api:插件能力调用的唯一入口。按「调用方 webview label → 插件 → manifest 权限」
//! 逐级校验后分发(spike 结论:Tauri ACL 对 local origin 的自有 command 不设防,
//! 插件权限必须由这一层业务鉴权兜底)。

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager, State, Webview};

use crate::plugin::manifest::permission;
use crate::plugin::registry::PluginState;
use crate::plugin::{container, runtime};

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
    match (domain.as_str(), method.as_str()) {
        ("http", "send") => {
            ensure_permission(
                &plugin_id,
                &plugin.manifest.permissions,
                permission::HTTP_REQUEST,
            )?;
            let request: crate::http_tool::SendRequest =
                serde_json::from_value(args).map_err(|err| format!("请求参数无效: {err}"))?;
            let http = app.state::<crate::http_tool::HttpState>();
            return http.send(&plugin_id, request).await.and_then(|response| {
                serde_json::to_value(response).map_err(|err| err.to_string())
            });
        }
        ("http", "cancel") => {
            ensure_permission(
                &plugin_id,
                &plugin.manifest.permissions,
                permission::HTTP_REQUEST,
            )?;
            let id = args
                .get("id")
                .and_then(Value::as_str)
                .ok_or("缺少请求 id")?;
            app.state::<crate::http_tool::HttpState>()
                .cancel(&plugin_id, id)?;
            return Ok(Value::Null);
        }
        ("panel", "focus") => {
            runtime::focus_plugin(&app, &plugin_id).await?;
            return Ok(Value::Null);
        }
        ("panel", "hide") | ("lifecycle", "closeSelf") => {
            runtime::hide_panel(&app).await?;
            return Ok(Value::Null);
        }
        _ => {}
    }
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
#[serde(rename_all = "camelCase")]
pub struct PluginInfo {
    pub id: String,
    pub name: String,
    pub icon_text: Option<String>,
    pub description: String,
    pub search_placeholder: Option<String>,
}

#[tauri::command]
pub fn list_plugins(state: State<'_, PluginState>) -> Vec<PluginInfo> {
    state
        .registry
        .list()
        .map(|plugin| PluginInfo {
            id: plugin.manifest.id.clone(),
            name: plugin.manifest.name.clone(),
            icon_text: plugin.manifest.icon_text.clone(),
            description: plugin.manifest.description.clone(),
            search_placeholder: plugin.manifest.search_placeholder.clone(),
        })
        .collect()
}

#[tauri::command]
pub async fn initialize_plugins(app: AppHandle) -> Result<runtime::Activation, String> {
    runtime::initialize(&app).await
}

#[tauri::command]
pub async fn open_plugin(
    app: AppHandle,
    plugin_id: String,
    query: String,
) -> Result<Option<runtime::Activation>, String> {
    runtime::activate(&app, &plugin_id, query, false).await
}

#[tauri::command]
pub async fn hide_plugins(app: AppHandle) -> Result<(), String> {
    runtime::hide_plugins(&app).await;
    Ok(())
}

#[tauri::command]
pub async fn query_plugin(app: AppHandle, plugin_id: String, query: String) -> Result<(), String> {
    runtime::query(&app, &plugin_id, query).await
}

#[tauri::command]
pub async fn plugin_ready(app: AppHandle, webview: Webview) -> Result<(), String> {
    let id = container::plugin_id_of_label(webview.label()).ok_or("调用方不是插件")?;
    if app.state::<PluginState>().registry.get(&id).is_none() {
        return Err("未知内置插件".into());
    }
    runtime::ready(&app, webview.label()).await
}

#[tauri::command]
pub async fn send_plugin_key(
    app: AppHandle,
    plugin_id: String,
    key: String,
    ctrl: bool,
) -> Result<(), String> {
    runtime::send_key(&app, &plugin_id, key, ctrl).await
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
        ("panel", "focusSearch") => {
            if let Some(main) = app.get_webview("main") {
                main.set_focus().map_err(|err| err.to_string())?;
                main.emit("plugin://focus-search", ())
                    .map_err(|err| err.to_string())?;
            }
            Ok(Value::Null)
        }
        ("json", "format") => {
            let text = args
                .get("text")
                .and_then(Value::as_str)
                .ok_or("缺少 JSON 内容")?;
            let compact = args
                .get("compact")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            crate::json_tool::format(text, compact).map(Value::String)
        }
        ("json", "filter") => {
            let text = args
                .get("text")
                .and_then(Value::as_str)
                .ok_or("缺少 JSON 内容")?;
            let expression = args
                .get("expression")
                .and_then(Value::as_str)
                .ok_or("缺少过滤表达式")?;
            crate::json_tool::filter(text, expression).map(Value::String)
        }
        ("json", "transform") => {
            let text = args
                .get("text")
                .and_then(Value::as_str)
                .ok_or("缺少 JSON 内容")?;
            let operation = args
                .get("operation")
                .and_then(Value::as_str)
                .ok_or("缺少操作类型")?;
            crate::json_tool::transform(text, operation).map(Value::String)
        }
        // ---- clipboard ----
        ("clipboard", "readText") => {
            ensure_permission(plugin_id, permissions, permission::CLIPBOARD_READ)?;
            use clipboard_rs::{Clipboard, ClipboardContext};
            let context = ClipboardContext::new().map_err(|err| err.to_string())?;
            let text = context.get_text().map_err(|err| err.to_string())?;
            if text.len() > 4 * 1024 * 1024 {
                return Err("剪贴板文本超过 4 MB，请手动粘贴".into());
            }
            Ok(Value::String(text))
        }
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
            app.state::<super::storage::PluginStorage>()
                .get(plugin_id, &key)
        }
        ("storage", "set") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            let key = required_key(&args)?;
            let value = args.get("value").cloned().unwrap_or(Value::Null);
            app.state::<super::storage::PluginStorage>()
                .update(plugin_id, key, Some(value))?;
            Ok(Value::Null)
        }
        ("storage", "remove") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            let key = required_key(&args)?;
            app.state::<super::storage::PluginStorage>()
                .update(plugin_id, key, None)?;
            Ok(Value::Null)
        }
        ("storage", "keys") => {
            ensure_permission(plugin_id, permissions, permission::STORAGE)?;
            Ok(json!(app
                .state::<super::storage::PluginStorage>()
                .keys(plugin_id)?))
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
