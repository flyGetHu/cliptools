//! plugin.json 规范 v0 的解析与校验,设计文档 docs/design/plugin-architecture.md §3。

use serde::{Deserialize, Serialize};

/// 插件权限标识(clipboard:event 与 input:paste 为敏感权限,
/// 能力声明供仓库内部校验，不提供第三方安装或权限审批)
pub mod permission {
    /// 读当前剪贴板
    pub const CLIPBOARD_READ: &str = "clipboard:read";
    /// 写剪贴板
    pub const CLIPBOARD_WRITE: &str = "clipboard:write";
    /// 订阅复制事件(敏感:可感知用户全部复制行为)
    pub const CLIPBOARD_EVENT: &str = "clipboard:event";
    /// 插件隔离 KV 存储
    pub const STORAGE: &str = "storage";
    /// 第一方 HTTP 调试器发送网络请求
    pub const HTTP_REQUEST: &str = "http:request";
    /// 模拟按键粘贴回原应用(敏感,P0 仅第一方)
    pub const INPUT_PASTE: &str = "input:paste";
    /// 打开外部 URL(P1 再开放)
    pub const SHELL_OPEN: &str = "shell:open";

    pub const ALL: [&str; 7] = [
        CLIPBOARD_READ,
        CLIPBOARD_WRITE,
        CLIPBOARD_EVENT,
        STORAGE,
        HTTP_REQUEST,
        INPUT_PASTE,
        SHELL_OPEN,
    ];
}

/// manifest 声明的 cliptoolsApi 大版本(当前 v0)
pub const CURRENT_API_VERSION: u8 = 0;

/// 关键字路由条目:面板输入 command 后按空格触发进入插件
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct PluginKeyword {
    pub command: String,
    #[serde(default)]
    pub description: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct PluginManifest {
    pub id: String,
    pub name: String,
    #[serde(default, rename = "iconText")]
    pub icon_text: Option<String>,
    #[serde(default)]
    pub description: String,
    #[serde(default, rename = "searchPlaceholder")]
    pub search_placeholder: Option<String>,
    pub version: String,
    /// 兼容 `"0"` 与 `0` 两种写法(规范推荐字符串)
    #[serde(
        rename = "cliptoolsApi",
        default = "default_api_version",
        deserialize_with = "parse_api_version"
    )]
    pub cliptools_api: u8,
    /// 插件入口,相对插件根目录的路径
    pub main: String,
    /// 兼容早期描述文件；运行时不以此字段决定默认插件或后台任务
    #[serde(default)]
    pub persistent: bool,
    #[serde(default)]
    pub keywords: Vec<PluginKeyword>,
    #[serde(default)]
    pub permissions: Vec<String>,
}

fn default_api_version() -> u8 {
    CURRENT_API_VERSION
}

fn parse_api_version<'de, D>(deserializer: D) -> Result<u8, D::Error>
where
    D: serde::Deserializer<'de>,
{
    use serde::de::Error;
    match serde_json::Value::deserialize(deserializer)? {
        serde_json::Value::Number(number) => number
            .as_u64()
            .and_then(|value| u8::try_from(value).ok())
            .ok_or_else(|| D::Error::custom("cliptoolsApi 数字超出 0-255")),
        serde_json::Value::String(text) => text
            .parse()
            .map_err(|_| D::Error::custom("cliptoolsApi 须为数字或数字字符串")),
        _ => Err(D::Error::custom("cliptoolsApi 须为数字或数字字符串")),
    }
}

impl PluginManifest {
    /// 从 plugin.json 文本解析并校验,返回首个错误
    pub fn parse(json: &str) -> Result<Self, String> {
        let manifest: PluginManifest =
            serde_json::from_str(json).map_err(|err| format!("plugin.json 解析失败: {err}"))?;
        manifest.validate()?;
        Ok(manifest)
    }

    pub fn validate(&self) -> Result<(), String> {
        if !valid_plugin_id(&self.id) {
            return Err(format!(
                "非法插件 id \"{}\":须为反向域名风格,以 . 分段且每段仅限字母数字与 -_",
                self.id
            ));
        }
        if self.name.trim().is_empty() || self.name.chars().count() > 50 {
            return Err("插件 name 须为 1-50 个字符".into());
        }
        if semver_loose_invalid(&self.version) {
            return Err(format!("非法版本号 \"{}\":须为 x.y.z 形态", self.version));
        }
        if self.cliptools_api != CURRENT_API_VERSION {
            return Err(format!(
                "不支持的 cliptoolsApi 版本 {}(当前 {})",
                self.cliptools_api, CURRENT_API_VERSION
            ));
        }
        if !is_safe_rel_path(&self.main) {
            return Err(format!(
                "非法入口路径 \"{}\":须为插件根内相对路径",
                self.main
            ));
        }
        if self
            .permissions
            .iter()
            .any(|p| p == permission::INPUT_PASTE)
        {
            // input:paste(模拟按键)P0 仅第一方经壳直连 command 使用,不经 plugin_api,
            // 一律拒绝声明;P0 第三步收敛通道时引入第一方信任机制后再评估放行
            return Err("input:paste 权限暂不开放声明(P0 仅第一方)".into());
        }
        for keyword in &self.keywords {
            if keyword.command.trim().is_empty()
                || keyword.command.chars().count() > 30
                || keyword.command.contains(char::is_whitespace)
            {
                return Err(format!("非法关键字 \"{}\"", keyword.command));
            }
        }
        let known = permission::ALL;
        for perm in &self.permissions {
            if !known.contains(&perm.as_str()) {
                return Err(format!("未知权限 \"{perm}\",可用:{}", known.join(", ")));
            }
        }
        Ok(())
    }
}

/// 插件 id 仅允许反向域名风格:以 `.` 分段,每段非空且仅限字母数字与 `-_`,
/// 排除 `..`、空段等会被路径解析曲解的形态(protocol 层同样依赖此校验)
pub fn valid_plugin_id(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 190
        && id.split('.').all(|part| {
            !part.is_empty()
                && part
                    .chars()
                    .all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_')
        })
}

/// 入口路径须为相对路径且不含越界成分,交给 protocol 的 safe_join 前先粗校
fn is_safe_rel_path(path: &str) -> bool {
    !path.is_empty()
        && !path.starts_with('/')
        && !path.contains("..")
        && !path.contains(':')
        && path != "."
}

/// 语义化版本粗校验:主.次.修订三段数字即可
fn semver_loose_invalid(version: &str) -> bool {
    let parts: Vec<&str> = version.split('.').collect();
    parts.len() != 3
        || parts
            .iter()
            .any(|part| part.is_empty() || !part.chars().all(|c| c.is_ascii_digit()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn valid_json() -> String {
        r#"{
            "id": "com.cliptools.clipboard",
            "name": "剪贴板历史",
            "version": "0.1.0",
            "cliptoolsApi": "0",
            "main": "dist/index.html",
            "persistent": true,
            "keywords": [{"command": "clip", "description": "历史"}],
            "permissions": ["clipboard:read", "clipboard:write", "storage", "clipboard:event"]
        }"#
        .to_string()
    }

    #[test]
    fn parse_valid_manifest() {
        let manifest = PluginManifest::parse(&valid_json()).unwrap();
        assert_eq!(manifest.id, "com.cliptools.clipboard");
        assert!(manifest.persistent);
        assert_eq!(manifest.keywords.len(), 1);
        assert!(manifest
            .permissions
            .contains(&permission::CLIPBOARD_READ.to_string()));
        assert!(!manifest
            .permissions
            .contains(&permission::INPUT_PASTE.to_string()));
    }

    #[test]
    fn parse_rejects_missing_required_field() {
        let json = r#"{"id": "a.b", "name": "x", "version": "1.0.0"}"#; // 缺 main
        assert!(PluginManifest::parse(json).unwrap_err().contains("main"));
    }

    #[test]
    fn parse_rejects_bad_values() {
        let base = serde_json::from_str::<serde_json::Value>(&valid_json()).unwrap();

        let mutate = |key: &str, value: serde_json::Value| {
            let mut doc = base.clone();
            doc[key] = value;
            doc.to_string()
        };

        // 非法 id:路径穿越成分 / 空段 / 中文
        assert!(PluginManifest::parse(&mutate("id", json!(".."))).is_err());
        assert!(PluginManifest::parse(&mutate("id", json!("a..b"))).is_err());
        assert!(PluginManifest::parse(&mutate("id", json!("工具.箱"))).is_err());
        // 版本
        assert!(PluginManifest::parse(&mutate("version", json!("1.0"))).is_err());
        assert!(PluginManifest::parse(&mutate("version", json!("v1.0.0"))).is_err());
        // API 大版本不匹配
        assert!(PluginManifest::parse(&mutate("cliptoolsApi", json!(1))).is_err());
        // 入口路径越界
        assert!(PluginManifest::parse(&mutate("main", json!("../outside.html"))).is_err());
        assert!(PluginManifest::parse(&mutate("main", json!("C:/x.html"))).is_err());
        assert!(PluginManifest::parse(&mutate("main", json!("/abs.html"))).is_err());
        // 未知权限
        assert!(PluginManifest::parse(&mutate("permissions", json!(["fs:read"]))).is_err());
        // 含空白的关键字
        assert!(PluginManifest::parse(&mutate("keywords", json!([{"command": "a b"}]))).is_err());
        // input:paste P0 一律拒绝声明(非 persistent 也一样)
        assert!(PluginManifest::parse(&mutate("permissions", json!(["input:paste"]))).is_err());
        let non_persistent = r#"{"id":"c.x","name":"C","version":"0.0.1","main":"i.html",
            "permissions":["input:paste"]}"#;
        assert!(PluginManifest::parse(non_persistent).is_err());
    }

    #[test]
    fn parse_defaults_optional_fields() {
        let json = r#"{"id": "a.b", "name": "x", "version": "0.0.1", "main": "index.html"}"#;
        let manifest = PluginManifest::parse(json).unwrap();
        assert!(!manifest.persistent);
        assert!(manifest.keywords.is_empty());
        assert!(manifest.permissions.is_empty());
        assert_eq!(manifest.cliptools_api, CURRENT_API_VERSION);
    }
}
