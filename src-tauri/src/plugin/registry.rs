//! 仅装载编译进宿主的第一方清单。安装目录中的其他目录不会成为插件。
use super::manifest::PluginManifest;
use serde::Deserialize;
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

pub const DEFAULT_PLUGIN_ID: &str = "com.cliptools.clipboard";

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct BuiltinPlugin {
    pub id: String,
    pub directory: String,
    pub default_hotkey: String,
}

pub fn builtins() -> Vec<BuiltinPlugin> {
    serde_json::from_str(include_str!("../../../plugins/builtin.json"))
        .expect("仓库内置插件清单必须有效")
}

#[derive(Debug, Clone)]
pub struct RegisteredPlugin {
    pub manifest: PluginManifest,
    pub root: PathBuf,
}

pub struct PluginState {
    pub registry: PluginRegistry,
}

#[derive(Debug, Default)]
pub struct PluginRegistry {
    plugins: BTreeMap<String, RegisteredPlugin>,
}

impl PluginRegistry {
    pub fn load_builtins(base: &Path) -> Self {
        let mut registry = Self::default();
        for builtin in builtins() {
            let result = (|| {
                let base = base.canonicalize().map_err(|err| err.to_string())?;
                let root = base
                    .join(&builtin.directory)
                    .canonicalize()
                    .map_err(|err| err.to_string())?;
                if !root.starts_with(&base) {
                    return Err("内置插件目录越界".to_string());
                }
                let json = std::fs::read_to_string(root.join("plugin.json"))
                    .map_err(|err| err.to_string())?;
                let manifest = PluginManifest::parse(&json)?;
                if manifest.id != builtin.id {
                    return Err("manifest id 与内置清单不匹配".to_string());
                }
                let entry = super::protocol::safe_join(&root, Path::new(&manifest.main))
                    .filter(|path| path.is_file())
                    .ok_or_else(|| "内置插件入口缺失，请重新构建或安装应用".to_string())?;
                log::info!("已装载内置插件 {}: {}", manifest.id, entry.display());
                Ok(RegisteredPlugin { manifest, root })
            })();
            match result {
                Ok(plugin) => {
                    registry.plugins.insert(builtin.id, plugin);
                }
                Err(err) => log::error!("内置插件 {} 不可用: {err}", builtin.id),
            }
        }
        registry
    }

    pub fn get(&self, plugin_id: &str) -> Option<&RegisteredPlugin> {
        self.plugins.get(plugin_id)
    }

    pub fn list(&self) -> impl Iterator<Item = &RegisteredPlugin> {
        self.plugins.values()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_builtins_with_matching_id_and_entry_are_loaded() {
        let base = std::env::temp_dir().join(format!("cliptools-builtins-{}", std::process::id()));
        for (dir, id) in [
            ("clipboard", DEFAULT_PLUGIN_ID),
            ("json", "external.imposter"),
            ("external", "external.plugin"),
        ] {
            let root = base.join(dir);
            std::fs::create_dir_all(&root).unwrap();
            std::fs::write(
                root.join("plugin.json"),
                serde_json::json!({
                    "id": id, "name": dir, "version": "0.1.0", "main": "index.html"
                })
                .to_string(),
            )
            .unwrap();
            std::fs::write(root.join("index.html"), "test").unwrap();
        }
        let registry = PluginRegistry::load_builtins(&base);
        assert_eq!(registry.list().count(), 1);
        assert!(registry.get(DEFAULT_PLUGIN_ID).is_some());
        assert!(registry.get("external.plugin").is_none());
        std::fs::remove_file(base.join("clipboard/index.html")).unwrap();
        assert_eq!(PluginRegistry::load_builtins(&base).list().count(), 0);
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn builtin_catalog_has_unique_ids_directories_and_valid_shortcuts() {
        let mut ids = std::collections::HashSet::new();
        let mut directories = std::collections::HashSet::new();
        let mut shortcuts = std::collections::HashSet::new();
        for entry in builtins() {
            assert!(super::super::manifest::valid_plugin_id(&entry.id));
            assert!(ids.insert(entry.id));
            assert!(!entry.directory.contains(['/', '\\', '.']));
            assert!(directories.insert(entry.directory));
            assert!(shortcuts.insert(crate::hotkey::validate(&entry.default_hotkey).unwrap().id()));
        }
        assert!(ids.contains(DEFAULT_PLUGIN_ID));
    }
}
