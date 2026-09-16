//! 第一方插件 KV：同一插件的读改写串行化，写入成功后原子替换正式文件。
use serde_json::{Map, Value};
use std::{
    collections::BTreeMap,
    fs,
    io::Write,
    path::PathBuf,
    sync::{Arc, Mutex},
};

type PluginLock = Arc<Mutex<()>>;
const QUOTA_BYTES: usize = 50 * 1024 * 1024;

pub struct PluginStorage {
    root: PathBuf,
    locks: Mutex<BTreeMap<String, PluginLock>>,
}

impl PluginStorage {
    pub fn new(root: PathBuf) -> Self {
        Self {
            root,
            locks: Mutex::new(BTreeMap::new()),
        }
    }

    fn access<T>(
        &self,
        id: &str,
        operation: impl FnOnce(PathBuf, Map<String, Value>) -> Result<T, String>,
    ) -> Result<T, String> {
        let lock = self
            .locks
            .lock()
            .map_err(|_| "插件存储锁已中毒")?
            .entry(id.into())
            .or_default()
            .clone();
        let _guard = lock.lock().map_err(|_| "插件存储锁已中毒")?;
        fs::create_dir_all(&self.root).map_err(|e| e.to_string())?;
        let path = self.root.join(format!("{id}.json"));
        let values = match fs::read(&path) {
            Ok(bytes) => {
                serde_json::from_slice(&bytes).map_err(|e| format!("插件存储损坏: {e}"))?
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Map::new(),
            Err(e) => return Err(format!("读取插件存储失败: {e}")),
        };
        operation(path, values)
    }

    pub fn get(&self, id: &str, key: &str) -> Result<Value, String> {
        self.access(id, |_, values| {
            Ok(values.get(key).cloned().unwrap_or(Value::Null))
        })
    }

    pub fn keys(&self, id: &str) -> Result<Vec<String>, String> {
        self.access(id, |_, values| {
            Ok(values.into_iter().map(|(key, _)| key).collect())
        })
    }

    pub fn update(&self, id: &str, key: String, value: Option<Value>) -> Result<(), String> {
        self.access(id, |path, mut values| {
            match value {
                Some(value) => {
                    values.insert(key, value);
                }
                None => {
                    values.remove(&key);
                }
            }
            let bytes = serde_json::to_vec(&values).map_err(|e| e.to_string())?;
            if bytes.len() > QUOTA_BYTES {
                return Err("插件存储超出 50 MB 配额".into());
            }
            let temp = path.with_extension("json.tmp");
            let mut file = fs::File::create(&temp).map_err(|e| format!("写入插件存储失败: {e}"))?;
            file.write_all(&bytes)
                .and_then(|_| file.sync_all())
                .map_err(|e| format!("写入插件存储失败: {e}"))?;
            drop(file);
            fs::rename(&temp, &path).map_err(|e| format!("保存插件存储失败: {e}"))
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn storage(tag: &str) -> PluginStorage {
        let path = std::env::temp_dir().join(format!(
            "cliptools-kv-{tag}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        PluginStorage::new(path)
    }
    #[test]
    fn concurrent_writes_preserve_every_key_and_plugin_isolation() {
        let storage = Arc::new(storage("concurrent"));
        let barrier = Arc::new(std::sync::Barrier::new(24));
        let threads: Vec<_> = (0..24)
            .map(|i| {
                let storage = storage.clone();
                let barrier = barrier.clone();
                std::thread::spawn(move || {
                    barrier.wait();
                    storage
                        .update("first", i.to_string(), Some(Value::from(i)))
                        .unwrap();
                })
            })
            .collect();
        for thread in threads {
            thread.join().unwrap();
        }
        assert_eq!(storage.keys("first").unwrap().len(), 24);
        assert!(storage.keys("second").unwrap().is_empty());
        storage.update("first", "0".into(), None).unwrap();
        assert_eq!(storage.keys("first").unwrap().len(), 23);
        assert_eq!(storage.get("first", "23").unwrap(), Value::from(23));
    }
    #[test]
    fn failed_save_preserves_previous_file() {
        let storage = storage("failure");
        storage
            .update("first", "saved".into(), Some(Value::from(1)))
            .unwrap();
        fs::create_dir(storage.root.join("first.json.tmp")).unwrap();
        assert!(storage
            .update("first", "saved".into(), Some(Value::from(2)))
            .is_err());
        let reopened = PluginStorage::new(storage.root.clone());
        assert_eq!(reopened.get("first", "saved").unwrap(), Value::from(1));
    }
}
