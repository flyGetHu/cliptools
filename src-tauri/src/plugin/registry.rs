//! 插件注册表:扫描插件目录装载 manifest,提供 id / 关键字检索。
//! 单个插件损坏只记日志跳过,不阻断壳启动。

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use crate::plugin::manifest::PluginManifest;

#[derive(Debug, Clone)]
pub struct RegisteredPlugin {
    pub manifest: PluginManifest,
    /// 插件根目录(plugin.json 所在目录)。目录名与插件 id 不要求一致,
    /// 资源定位(plugin://)一律以注册表里的 root 为准
    pub root: PathBuf,
}

/// 插件运行时状态,setup 时装载一次;protocol 资源定位与 plugin_api 鉴权共用
pub struct PluginState {
    pub registry: PluginRegistry,
}

#[derive(Debug, Default)]
pub struct PluginRegistry {
    plugins: BTreeMap<String, RegisteredPlugin>,
}

impl PluginRegistry {
    /// 扫描插件基目录的每个子目录,读取并校验 plugin.json。
    /// id 冲突时保留先装载的,后到的拒绝并记日志。
    pub fn scan(base: &Path) -> Self {
        let mut registry = Self::default();
        // canonicalize 使 root 与 protocol handler 里的 canonical 路径同形(starts_with 可比)
        let base = base.canonicalize().unwrap_or_else(|_| base.to_path_buf());
        let Ok(entries) = std::fs::read_dir(&base) else {
            log::warn!("插件目录不可读,跳过扫描: {}", base.display());
            return registry;
        };
        let mut roots: Vec<PathBuf> = entries
            .filter_map(|entry| entry.ok())
            .map(|entry| entry.path())
            .filter(|path| path.is_dir())
            .collect();
        roots.sort();
        for root in roots {
            let manifest_path = root.join("plugin.json");
            if !manifest_path.is_file() {
                log::warn!("跳过无 plugin.json 的目录: {}", root.display());
                continue;
            }
            match std::fs::read_to_string(&manifest_path)
                .map_err(|err| err.to_string())
                .and_then(|json| PluginManifest::parse(&json))
            {
                Ok(manifest) => {
                    if registry.plugins.contains_key(&manifest.id) {
                        log::error!("插件 id {} 冲突,拒绝装载 {}", manifest.id, root.display());
                        continue;
                    }
                    log::info!(
                        "已装载插件 {} v{}(persistent={}, permissions=[{}])",
                        manifest.id,
                        manifest.version,
                        manifest.persistent,
                        manifest.permissions.join(",")
                    );
                    let id = manifest.id.clone();
                    registry
                        .plugins
                        .insert(id, RegisteredPlugin { manifest, root });
                }
                Err(err) => {
                    log::error!("插件 manifest 无效({}): {err}", root.display());
                }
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

    struct TempPlugins(PathBuf);

    impl TempPlugins {
        fn new(tag: &str) -> Self {
            let dir = std::env::temp_dir()
                .join(format!("cliptools-registry-{}-{tag}", std::process::id()));
            std::fs::create_dir_all(&dir).expect("创建测试插件目录失败");
            Self(dir)
        }

        fn add(&self, dir_name: &str, manifest_json: &str) {
            let dir = self.0.join(dir_name);
            std::fs::create_dir_all(&dir).expect("创建插件目录失败");
            std::fs::write(dir.join("plugin.json"), manifest_json).expect("写 manifest 失败");
        }
    }

    impl Drop for TempPlugins {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    const MANIFEST_A: &str = r#"{"id":"a.x","name":"A","version":"0.1.0","main":"index.html",
        "keywords":[{"command":"aa"}],"permissions":["storage"]}"#;
    const MANIFEST_B: &str =
        r#"{"id":"b.x","name":"B","version":"0.2.0","main":"dist/index.html","persistent":true}"#;

    #[test]
    fn scan_loads_valid_plugins() {
        let temp = TempPlugins::new("loads");
        temp.add("a", MANIFEST_A);
        temp.add("b", MANIFEST_B);
        let registry = PluginRegistry::scan(&temp.0);
        assert_eq!(registry.list().count(), 2);
        assert!(registry.get("a.x").is_some());
        assert!(registry.get("b.x").unwrap().manifest.persistent);
        assert_eq!(
            registry
                .list()
                .find(|p| p.manifest.id == "a.x")
                .unwrap()
                .manifest
                .keywords
                .iter()
                .map(|kw| kw.command.as_str())
                .collect::<Vec<_>>(),
            vec!["aa"]
        );
    }

    #[test]
    fn scan_skips_invalid_and_conflicting() {
        let temp = TempPlugins::new("skips");
        temp.add("good", MANIFEST_A);
        // 无效 manifest(缺 name)
        temp.add(
            "broken",
            r#"{"id":"z.z","version":"1.0.0","main":"i.html"}"#,
        );
        // 与 good 的 id 冲突
        temp.add("dup", MANIFEST_A);
        // 无 plugin.json 的目录
        std::fs::create_dir_all(temp.0.join("empty")).unwrap();
        // 一个非目录文件
        std::fs::write(temp.0.join("readme.txt"), "x").unwrap();

        let registry = PluginRegistry::scan(&temp.0);
        assert_eq!(registry.list().count(), 1);
        assert!(registry.get("z.z").is_none());
    }

    #[test]
    fn scan_missing_dir_yields_empty() {
        let registry = PluginRegistry::scan(Path::new("Z:/definitely-not-exist"));
        assert_eq!(registry.list().count(), 0);
    }
}
