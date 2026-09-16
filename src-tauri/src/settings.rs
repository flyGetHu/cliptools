use crate::plugin::registry::{builtins, DEFAULT_PLUGIN_ID};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::RwLock;

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum ClipboardPasteGesture {
    SingleClick,
    #[default]
    DoubleClick,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Settings {
    pub plugin_hotkeys: BTreeMap<String, String>,
    #[serde(default)]
    pub clipboard_paste_gesture: ClipboardPasteGesture,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            plugin_hotkeys: builtins()
                .into_iter()
                .map(|p| (p.id, p.default_hotkey))
                .collect(),
            clipboard_paste_gesture: ClipboardPasteGesture::default(),
        }
    }
}

impl Settings {
    fn parse(json: &str) -> Result<Self, serde_json::Error> {
        #[derive(Deserialize)]
        #[serde(rename_all = "camelCase")]
        struct Saved {
            hotkey: Option<String>,
            #[serde(default)]
            plugin_hotkeys: BTreeMap<String, String>,
            #[serde(default)]
            clipboard_paste_gesture: ClipboardPasteGesture,
        }
        let saved: Saved = serde_json::from_str(json)?;
        let mut settings = Self {
            clipboard_paste_gesture: saved.clipboard_paste_gesture,
            ..Self::default()
        };
        if let Some(hotkey) = saved.hotkey {
            settings
                .plugin_hotkeys
                .insert(DEFAULT_PLUGIN_ID.into(), hotkey);
        }
        for (id, hotkey) in saved.plugin_hotkeys {
            if settings.plugin_hotkeys.contains_key(&id) {
                settings.plugin_hotkeys.insert(id, hotkey);
            }
        }
        Ok(settings)
    }
}

pub struct SettingsStore {
    path: PathBuf,
    settings: RwLock<Settings>,
}

impl SettingsStore {
    pub fn open(data_dir: &Path) -> Self {
        let path = data_dir.join("settings.json");
        let settings = fs::read_to_string(&path)
            .ok()
            .and_then(|content| Settings::parse(&content).ok())
            .unwrap_or_default();
        Self {
            path,
            settings: RwLock::new(settings),
        }
    }

    pub fn get(&self) -> Result<Settings, String> {
        self.settings
            .read()
            .map(|s| s.clone())
            .map_err(|_| "设置锁已中毒".into())
    }

    pub fn set_hotkey(&self, plugin_id: &str, hotkey: String) -> Result<(), String> {
        self.update(|next| {
            let value = next
                .plugin_hotkeys
                .get_mut(plugin_id)
                .ok_or("未知内置插件")?;
            *value = hotkey;
            Ok(())
        })
    }

    pub fn set_clipboard_paste_gesture(
        &self,
        gesture: ClipboardPasteGesture,
    ) -> Result<(), String> {
        self.update(|next| {
            next.clipboard_paste_gesture = gesture;
            Ok(())
        })
    }

    fn update(
        &self,
        change: impl FnOnce(&mut Settings) -> Result<(), String>,
    ) -> Result<(), String> {
        let mut current = self
            .settings
            .write()
            .map_err(|_| "设置锁已中毒".to_string())?;
        let mut next = current.clone();
        change(&mut next)?;
        let json = serde_json::to_string_pretty(&next).map_err(|err| err.to_string())?;
        let temp = self.path.with_extension("json.tmp");
        fs::write(&temp, json).map_err(|err| format!("写入设置失败: {err}"))?;
        fs::rename(&temp, &self.path).map_err(|err| format!("保存设置失败: {err}"))?;
        *current = next;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn legacy_hotkey_is_preserved_and_new_plugins_get_defaults() {
        let settings = Settings::parse(r#"{"hotkey":"ctrl+alt+v"}"#).unwrap();
        assert_eq!(
            settings.clipboard_paste_gesture,
            ClipboardPasteGesture::DoubleClick
        );
        assert_eq!(settings.plugin_hotkeys[DEFAULT_PLUGIN_ID], "ctrl+alt+v");
        assert_eq!(settings.plugin_hotkeys["com.cliptools.json"], "ctrl+alt+j");
        let settings = Settings::parse(r#"{"hotkey":"alt+space","pluginHotkeys":{"com.cliptools.clipboard":"ctrl+shift+v","external.plugin":"alt+z"}}"#).unwrap();
        assert_eq!(settings.plugin_hotkeys[DEFAULT_PLUGIN_ID], "ctrl+shift+v");
        assert!(!settings.plugin_hotkeys.contains_key("external.plugin"));
    }

    #[test]
    fn failed_write_does_not_change_memory_or_saved_settings() {
        let dir = std::env::temp_dir().join(format!("cliptools-settings-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let store = SettingsStore::open(&dir);
        store
            .set_hotkey(DEFAULT_PLUGIN_ID, "ctrl+alt+v".into())
            .unwrap();
        assert_eq!(
            SettingsStore::open(&dir).get().unwrap().plugin_hotkeys[DEFAULT_PLUGIN_ID],
            "ctrl+alt+v"
        );
        fs::create_dir(dir.join("settings.json.tmp")).unwrap();
        assert!(store.set_hotkey(DEFAULT_PLUGIN_ID, "alt+x".into()).is_err());
        assert_eq!(
            store.get().unwrap().plugin_hotkeys[DEFAULT_PLUGIN_ID],
            "ctrl+alt+v"
        );
        assert_eq!(
            SettingsStore::open(&dir).get().unwrap().plugin_hotkeys[DEFAULT_PLUGIN_ID],
            "ctrl+alt+v"
        );
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn paste_gesture_survives_restart_and_hotkey_updates() {
        let dir = std::env::temp_dir().join(format!("cliptools-gesture-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let store = SettingsStore::open(&dir);
        store
            .set_clipboard_paste_gesture(ClipboardPasteGesture::SingleClick)
            .unwrap();
        store
            .set_hotkey(DEFAULT_PLUGIN_ID, "ctrl+shift+v".into())
            .unwrap();
        let reopened = SettingsStore::open(&dir);
        let saved = reopened.get().unwrap();
        assert_eq!(
            saved.clipboard_paste_gesture,
            ClipboardPasteGesture::SingleClick
        );
        assert_eq!(saved.plugin_hotkeys[DEFAULT_PLUGIN_ID], "ctrl+shift+v");
        reopened
            .set_clipboard_paste_gesture(ClipboardPasteGesture::DoubleClick)
            .unwrap();
        let saved = SettingsStore::open(&dir).get().unwrap();
        assert_eq!(
            saved.clipboard_paste_gesture,
            ClipboardPasteGesture::DoubleClick
        );
        assert_eq!(saved.plugin_hotkeys[DEFAULT_PLUGIN_ID], "ctrl+shift+v");

        fs::create_dir(dir.join("settings.json.tmp")).unwrap();
        assert!(reopened
            .set_clipboard_paste_gesture(ClipboardPasteGesture::SingleClick)
            .is_err());
        assert_eq!(
            reopened.get().unwrap().clipboard_paste_gesture,
            ClipboardPasteGesture::DoubleClick
        );
        assert_eq!(
            SettingsStore::open(&dir)
                .get()
                .unwrap()
                .clipboard_paste_gesture,
            ClipboardPasteGesture::DoubleClick
        );
        fs::remove_dir_all(dir).unwrap();
    }
}
