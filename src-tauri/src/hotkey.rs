use crate::plugin::{registry::PluginState, runtime};
use std::collections::BTreeMap;
use std::str::FromStr;
use std::sync::Mutex;
use tauri::{AppHandle, Emitter, Manager};
use tauri_plugin_global_shortcut::{GlobalShortcutExt, Modifiers, Shortcut, ShortcutState};

#[derive(Default)]
pub struct HotkeyState(pub Mutex<Bindings>);

#[derive(Default)]
pub struct Bindings {
    shortcuts: BTreeMap<String, String>,
    errors: BTreeMap<String, String>,
    recording: Option<String>,
}

#[derive(serde::Serialize)]
#[serde(rename_all = "camelCase")]
pub struct HotkeyInfo {
    pub plugin_id: String,
    pub name: String,
    pub shortcut: String,
    pub error: Option<String>,
}

pub fn validate(shortcut: &str) -> Result<Shortcut, String> {
    let parsed =
        Shortcut::from_str(shortcut).map_err(|_| format!("无法识别的快捷键: {shortcut}"))?;
    if parsed
        .mods
        .intersects(Modifiers::CONTROL | Modifiers::ALT | Modifiers::SUPER)
    {
        Ok(parsed)
    } else {
        Err(format!("快捷键需包含 Ctrl、Alt 或系统修饰键: {shortcut}"))
    }
}

fn check_conflict(
    bindings: &BTreeMap<String, String>,
    plugin_id: &str,
    shortcut: &str,
) -> Result<(), String> {
    let parsed = validate(shortcut)?;
    for (id, existing) in bindings {
        if id != plugin_id && validate(existing).is_ok_and(|value| value.id() == parsed.id()) {
            return Err(format!("快捷键已分配给 {id}，请选择其他组合"));
        }
    }
    Ok(())
}

fn register(app: &AppHandle, plugin_id: &str, shortcut: &str) -> Result<(), String> {
    let parsed = validate(shortcut)?;
    let plugin_id = plugin_id.to_string();
    app.global_shortcut()
        .on_shortcut(parsed, move |app, _, event| {
            if event.state == ShortcutState::Pressed {
                let state = app.state::<HotkeyState>();
                let Ok(bindings) = state.0.try_lock() else {
                    return;
                };
                if let Some(recording_id) = &bindings.recording {
                    if let Some(shortcut) = bindings.shortcuts.get(&plugin_id) {
                        let _ = app.emit_to(
                            "main",
                            "hotkey://recorded",
                            serde_json::json!({
                                "pluginId": recording_id, "shortcut": shortcut
                            }),
                        );
                    }
                } else {
                    runtime::launch(app, plugin_id.clone(), true);
                }
            }
        })
        .map_err(|err| format!("快捷键 {shortcut} 注册失败，可能被其他应用占用: {err}"))
}

fn restore(app: &AppHandle, bindings: &mut Bindings) {
    bindings.errors.clear();
    let mut registered = BTreeMap::new();
    for (id, shortcut) in &bindings.shortcuts {
        if let Ok(parsed) = validate(shortcut) {
            if let Some(other) = registered.get(&parsed.id()) {
                bindings
                    .errors
                    .insert(id.clone(), format!("快捷键与 {other} 冲突，请重新设置"));
                continue;
            }
        }
        if let Err(err) = register(app, id, shortcut) {
            log::warn!("{id}: {err}");
            bindings.errors.insert(id.clone(), err);
        } else if let Ok(parsed) = validate(shortcut) {
            let plugins = app.state::<PluginState>();
            let name = plugins
                .registry
                .get(id)
                .map(|p| p.manifest.name.clone())
                .unwrap_or_else(|| id.clone());
            registered.insert(parsed.id(), name);
        }
    }
}

pub fn initialize(app: &AppHandle) -> Result<(), String> {
    let saved = app.state::<crate::commands::AppState>().settings.get()?;
    let plugins = app.state::<PluginState>();
    let state = app.state::<HotkeyState>();
    let mut bindings = state.0.lock().map_err(|_| "快捷键锁已中毒")?;
    bindings.shortcuts = saved
        .plugin_hotkeys
        .into_iter()
        .filter(|(id, _)| plugins.registry.get(id).is_some())
        .collect();
    restore(app, &mut bindings);
    Ok(())
}

pub fn list(app: &AppHandle) -> Result<Vec<HotkeyInfo>, String> {
    let plugins = app.state::<PluginState>();
    let state = app.state::<HotkeyState>();
    let bindings = state.0.lock().map_err(|_| "快捷键锁已中毒")?;
    Ok(plugins
        .registry
        .list()
        .map(|p| HotkeyInfo {
            plugin_id: p.manifest.id.clone(),
            name: p.manifest.name.clone(),
            shortcut: bindings
                .shortcuts
                .get(&p.manifest.id)
                .cloned()
                .unwrap_or_default(),
            error: bindings.errors.get(&p.manifest.id).cloned(),
        })
        .collect())
}

pub fn begin_record(app: &AppHandle, plugin_id: &str) -> Result<(), String> {
    let state = app.state::<HotkeyState>();
    let mut bindings = state.0.lock().map_err(|_| "快捷键锁已中毒")?;
    if !bindings.shortcuts.contains_key(plugin_id) {
        return Err("未知内置插件".into());
    }
    if bindings.recording.is_some() {
        return Err("已有快捷键正在录制".into());
    }
    // 保持注册；已注册组合通过回调回传给录制页，避免 Alt+Space 被系统菜单截获。
    bindings.recording = Some(plugin_id.into());
    Ok(())
}

pub fn cancel_record(app: &AppHandle) -> Result<(), String> {
    let state = app.state::<HotkeyState>();
    let mut bindings = state.0.lock().map_err(|_| "快捷键锁已中毒")?;
    bindings.recording = None;
    Ok(())
}

pub fn commit_record(app: &AppHandle, plugin_id: &str, shortcut: &str) -> Result<(), String> {
    let state = app.state::<HotkeyState>();
    let mut bindings = state.0.lock().map_err(|_| "快捷键锁已中毒")?;
    if bindings.recording.as_deref() != Some(plugin_id) {
        return Err("录制已结束，请重新录制".into());
    }
    bindings.recording = None;
    check_conflict(&bindings.shortcuts, plugin_id, shortcut).map_err(|mut err| {
        for plugin in app.state::<PluginState>().registry.list() {
            err = err.replace(&plugin.manifest.id, &plugin.manifest.name);
        }
        err
    })?;
    let parsed = validate(shortcut)?;
    let original = bindings
        .shortcuts
        .get(plugin_id)
        .cloned()
        .ok_or("未知内置插件")?;
    let old = validate(&original).ok();
    let same = old.is_some_and(|key| key.id() == parsed.id());
    let already_registered = same && app.global_shortcut().is_registered(parsed);
    if !already_registered {
        register(app, plugin_id, shortcut)?;
    }
    // 先持久化；失败时只撤销刚注册的新键，原键从未被移除。
    if let Err(err) = app
        .state::<crate::commands::AppState>()
        .settings
        .set_hotkey(plugin_id, shortcut.into())
    {
        if !already_registered {
            if let Err(rollback) = app.global_shortcut().unregister(parsed) {
                log::error!("撤销新快捷键失败: {rollback}");
            }
        }
        return Err(err);
    }
    if !same && !bindings.errors.contains_key(plugin_id) {
        if let Some(old) = old {
            if let Err(err) = app.global_shortcut().unregister(old) {
                // 回滚磁盘与新键，避免留下两个可触发的组合。
                let _ = app
                    .state::<crate::commands::AppState>()
                    .settings
                    .set_hotkey(plugin_id, original);
                let _ = app.global_shortcut().unregister(parsed);
                return Err(format!("注销旧快捷键失败: {err}"));
            }
        }
    }
    bindings.shortcuts.insert(plugin_id.into(), shortcut.into());
    bindings.errors.remove(plugin_id);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn validates_modifiers_and_detects_equivalent_combinations() {
        assert!(validate("alt+space").is_ok());
        assert!(validate("shift+a").is_err());
        assert!(validate("not+a+hotkey").is_err());
        let keys = BTreeMap::from([("clipboard".into(), "ctrl+alt+v".into())]);
        assert!(check_conflict(&keys, "json", "Alt+Control+KeyV").is_err());
        assert!(check_conflict(&keys, "clipboard", "alt+ctrl+v").is_ok());
        assert!(check_conflict(&keys, "json", "ctrl+alt+j").is_ok());
    }
}
