//! `plugin://` 自定义协议:把 `plugin://<插件id>/<相对路径>` 映射到插件根目录内的文件。
//! 安全边界:解析拒绝越界路径,读取前 canonicalize 双保险,防止路径穿越读到插件包外。

use std::borrow::Cow;
use std::path::{Component, Path, PathBuf};

use tauri::http::{Request, Response, StatusCode};
use tauri::{AppHandle, Manager, Url};

use crate::plugin::manifest::valid_plugin_id;

pub const PLUGIN_SCHEME: &str = "plugin";

/// 插件资源定位:插件 id + 插件根目录内的相对路径
#[derive(Debug, PartialEq, Eq)]
pub struct PluginAsset {
    pub plugin_id: String,
    pub rel_path: PathBuf,
}

/// 插件资源 URL 规范:`plugin://localhost/<插件id>/<路径>`。
/// host 必须是 localhost:Windows 上 wry 把它映射为 `http://plugin.localhost/<id>/<路径>`,
/// tauri 的 is_local_url 只认 `<协议名>.localhost` 域名——host 用插件 id 会被判为
/// Remote origin,导致 capability 不匹配、invoke 全部被拒(spike 实测踩坑)。
pub fn plugin_url(plugin_id: &str, rel_path: &str) -> Option<String> {
    if !valid_plugin_id(plugin_id) {
        return None;
    }
    format!("{PLUGIN_SCHEME}://localhost/{plugin_id}/{rel_path}")
        .parse::<Url>()
        .ok()
        .map(|url| url.to_string())
}

/// 从请求 URI 解析插件资源定位。兼容两种到达形态:
/// - 自定义 scheme 直达(实测 handler 收到原样):`plugin://localhost/<id>/<路径>`
/// - Windows WebView2 映射形态:`http://plugin.localhost/<id>/<路径>`
pub fn parse_plugin_uri(uri: &str) -> Option<PluginAsset> {
    let parsed = Url::parse(uri).ok()?;
    let path = match parsed.scheme() {
        PLUGIN_SCHEME => {
            if parsed.host_str() != Some("localhost") {
                return None;
            }
            parsed.path().to_string()
        }
        "http" | "https" => {
            if parsed.host_str() != Some("plugin.localhost") {
                return None;
            }
            parsed.path().to_string()
        }
        _ => return None,
    };
    let mut segments = path.trim_start_matches('/').split('/');
    let plugin_id = segments.next()?.to_string();
    if !valid_plugin_id(&plugin_id) {
        return None;
    }
    let rel = segments.collect::<Vec<_>>().join("/");
    if rel.is_empty() {
        return None;
    }
    Some(PluginAsset {
        plugin_id,
        rel_path: PathBuf::from(rel),
    })
}

/// 把相对路径安全地拼进插件根目录:拒绝 `..`、绝对路径、盘符等越界成分
pub fn safe_join(root: &Path, rel: &Path) -> Option<PathBuf> {
    let mut resolved = PathBuf::new();
    for component in rel.components() {
        match component {
            Component::Normal(part) => resolved.push(part),
            Component::CurDir => {}
            // ParentDir 弹栈后若超出插件根即拒绝;其余成分(RootDir/Prefix)一律拒绝
            Component::ParentDir => {
                if !resolved.pop() {
                    return None;
                }
            }
            Component::RootDir | Component::Prefix(_) => return None,
        }
    }
    Some(root.join(resolved))
}

pub fn content_type(path: &Path) -> &'static str {
    match path
        .extension()
        .and_then(|ext| ext.to_str())
        .map(|ext| ext.to_ascii_lowercase())
        .as_deref()
    {
        Some("html" | "htm") => "text/html; charset=utf-8",
        Some("js" | "mjs") => "text/javascript; charset=utf-8",
        Some("css") => "text/css; charset=utf-8",
        Some("json") => "application/json; charset=utf-8",
        Some("png") => "image/png",
        Some("jpg" | "jpeg") => "image/jpeg",
        Some("svg") => "image/svg+xml",
        Some("ico") => "image/x-icon",
        Some("woff2") => "font/woff2",
        _ => "application/octet-stream",
    }
}

/// 插件基目录:dev 直读仓库 plugins/(vite 构建产物);release 读打包资源目录。
/// dev 判断用 debug_assertions,与 tauri 的 dev/release profile 对齐。
pub fn plugins_base_dir<R: tauri::Runtime>(app: &AppHandle<R>) -> Option<PathBuf> {
    if cfg!(debug_assertions) {
        PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("..")
            .join("plugins")
            .canonicalize()
            .ok()
    } else {
        app.path()
            .resource_dir()
            .ok()
            .map(|dir| dir.join("plugins"))
    }
}

fn response(status: StatusCode, body: &str) -> Response<Cow<'static, [u8]>> {
    Response::builder()
        .status(status)
        .header("Content-Type", "text/plain; charset=utf-8")
        .body(Cow::Owned(body.as_bytes().to_vec()))
        .expect("构造协议响应失败")
}

/// protocol handler:解析 → 注册表定位插件根(目录名与 id 不要求一致)→ 越界拒绝 → 读文件返回
pub fn handle<R: tauri::Runtime>(
    ctx: tauri::UriSchemeContext<'_, R>,
    request: Request<Vec<u8>>,
) -> Response<Cow<'static, [u8]>> {
    handle_with_app(ctx.app_handle(), request)
}

fn handle_with_app<R: tauri::Runtime>(
    app: &AppHandle<R>,
    request: Request<Vec<u8>>,
) -> Response<Cow<'static, [u8]>> {
    log::debug!("[plugin://] 请求 {}", request.uri());
    let Some(asset) = parse_plugin_uri(&request.uri().to_string()) else {
        return response(StatusCode::BAD_REQUEST, "非法的插件资源地址");
    };
    let state = app.state::<crate::plugin::registry::PluginState>();
    let Some(plugin) = state.registry.get(&asset.plugin_id) else {
        return response(StatusCode::NOT_FOUND, "插件不存在");
    };
    let root = &plugin.root;
    let Some(path) = safe_join(root, &asset.rel_path) else {
        return response(StatusCode::FORBIDDEN, "路径越界被拒绝");
    };
    // canonicalize 双保险:safe_join 已挡相对越界,这里挡符号链接绕过
    let Ok(canonical) = path.canonicalize() else {
        return response(StatusCode::NOT_FOUND, "资源不存在");
    };
    if !canonical.starts_with(root) {
        return response(StatusCode::FORBIDDEN, "路径越界被拒绝");
    }
    match std::fs::read(&canonical) {
        Ok(bytes) => Response::builder()
            .header("Content-Type", content_type(&canonical))
            .body(Cow::Owned(bytes))
            .expect("构造协议响应失败"),
        Err(_) => response(StatusCode::NOT_FOUND, "资源不存在"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parse_windows_http_form() {
        let asset = parse_plugin_uri("http://plugin.localhost/spike-demo/index.html").unwrap();
        assert_eq!(asset.plugin_id, "spike-demo");
        assert_eq!(asset.rel_path, PathBuf::from("index.html"));

        let asset = parse_plugin_uri("http://plugin.localhost/a.b.c/assets/app.js?v=1").unwrap();
        assert_eq!(asset.plugin_id, "a.b.c");
        assert_eq!(asset.rel_path, PathBuf::from("assets/app.js"));
    }

    #[test]
    fn parse_unix_custom_scheme_form() {
        let asset = parse_plugin_uri("plugin://localhost/spike-demo/assets/index.html").unwrap();
        assert_eq!(asset.plugin_id, "spike-demo");
        assert_eq!(asset.rel_path, PathBuf::from("assets/index.html"));
    }

    #[test]
    fn plugin_url_roundtrip() {
        let url = plugin_url("a.b.c", "dist/index.html").unwrap();
        assert_eq!(url, "plugin://localhost/a.b.c/dist/index.html");
        let asset = parse_plugin_uri(&url).unwrap();
        assert_eq!(asset.plugin_id, "a.b.c");
        assert_eq!(asset.rel_path, PathBuf::from("dist/index.html"));
        assert!(plugin_url("../evil", "x").is_none());
    }

    #[test]
    fn parse_rejects_malformed() {
        assert!(parse_plugin_uri("http://plugin.localhost/").is_none());
        assert!(parse_plugin_uri("http://evil.localhost/x.html").is_none());
        assert!(parse_plugin_uri("http://example.com/spike/index.html").is_none());
        assert!(parse_plugin_uri("plugin://../secret.html").is_none());
        assert!(parse_plugin_uri("plugin://localhost/spike-demo/").is_none());
        assert!(parse_plugin_uri("https://other.tauri.app/x").is_none());
        assert!(parse_plugin_uri("not-a-url").is_none());
    }

    #[test]
    fn safe_join_blocks_traversal() {
        let root = Path::new("/data/plugins/demo");
        assert_eq!(
            safe_join(root, Path::new("a/b.js")),
            Some(PathBuf::from("/data/plugins/demo/a/b.js"))
        );
        // .. 在插件根内弹栈允许(等价重写),弹出到根外拒绝
        assert_eq!(
            safe_join(root, Path::new("a/../b.js")),
            Some(PathBuf::from("/data/plugins/demo/b.js"))
        );
        assert!(safe_join(root, Path::new("../secret.js")).is_none());
        assert!(safe_join(root, Path::new("a/../../secret.js")).is_none());
        // 绝对路径直接拒绝:`/etc/passwd` 在双平台都是 RootDir 成分;
        // 盘符仅 Windows 上是 Prefix 成分,macOS 上 `C:` 只是普通目录名(拼接仍在根内,无越界)
        assert!(safe_join(root, Path::new("/etc/passwd")).is_none());
        #[cfg(windows)]
        assert!(safe_join(root, Path::new("C:/Windows/system32")).is_none());
    }

    #[test]
    fn content_type_covers_common_assets() {
        assert!(content_type(Path::new("a.HTML")).starts_with("text/html"));
        assert_eq!(
            content_type(Path::new("a.js")),
            "text/javascript; charset=utf-8"
        );
        assert_eq!(content_type(Path::new("b.png")), "image/png");
        assert_eq!(content_type(Path::new("c")), "application/octet-stream");
    }
}
