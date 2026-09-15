use std::fs;
use std::path::{Path, PathBuf};
use std::sync::RwLock;

use serde::{Deserialize, Serialize};

/// 默认唤起快捷键(uTools 惯例)
pub const DEFAULT_HOTKEY: &str = "alt+space";

/// 应用设置。新增配置项时在此扩展,持久化为 app_data_dir/settings.json。
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Settings {
    pub hotkey: String,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            hotkey: DEFAULT_HOTKEY.to_string(),
        }
    }
}

pub struct SettingsStore {
    path: PathBuf,
    settings: RwLock<Settings>,
}

impl SettingsStore {
    /// 打开(或初始化)设置;文件缺失或损坏时回默认值,不阻断启动
    pub fn open(data_dir: &Path) -> Self {
        let path = data_dir.join("settings.json");
        let settings = fs::read_to_string(&path)
            .ok()
            .and_then(|content| serde_json::from_str(&content).ok())
            .unwrap_or_default();
        Self {
            path,
            settings: RwLock::new(settings),
        }
    }

    pub fn get(&self) -> Result<Settings, String> {
        self.settings
            .read()
            .map(|settings| settings.clone())
            .map_err(|_| "设置锁已中毒".to_string())
    }

    pub fn set_hotkey(&self, hotkey: String) -> Result<(), String> {
        let json = {
            let mut settings = self
                .settings
                .write()
                .map_err(|_| "设置锁已中毒".to_string())?;
            settings.hotkey = hotkey;
            serde_json::to_string_pretty(&*settings).map_err(|err| err.to_string())?
        };
        // 持久化失败时内存值已变,视为下次启动回退到磁盘旧值,调用方负责回滚注册
        fs::write(&self.path, json).map_err(|err| format!("写入设置失败: {err}"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(tag: &str) -> std::path::PathBuf {
        let dir = std::env::temp_dir().join(format!("cliptools-settings-{tag}"));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).expect("create temp dir");
        dir
    }

    #[test]
    fn open_missing_file_falls_back_to_default() {
        let dir = temp_dir("default");
        let store = SettingsStore::open(&dir);
        assert_eq!(store.get().expect("get").hotkey, DEFAULT_HOTKEY);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn set_hotkey_persists_and_reloads() {
        let dir = temp_dir("persist");
        {
            let store = SettingsStore::open(&dir);
            store.set_hotkey("ctrl+alt+v".into()).expect("set");
        }
        let reopened = SettingsStore::open(&dir);
        assert_eq!(reopened.get().expect("get").hotkey, "ctrl+alt+v");
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn corrupted_file_falls_back_to_default() {
        let dir = temp_dir("corrupt");
        fs::write(dir.join("settings.json"), "{not json").expect("write");
        let store = SettingsStore::open(&dir);
        assert_eq!(store.get().expect("get").hotkey, DEFAULT_HOTKEY);
        let _ = fs::remove_dir_all(&dir);
    }
}
