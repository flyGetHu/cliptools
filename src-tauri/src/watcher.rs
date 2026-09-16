use std::hash::Hasher;
use std::sync::{Arc, Mutex};

use clipboard_rs::common::RustImage;
use clipboard_rs::{
    Clipboard, ClipboardContext, ClipboardHandler, ClipboardWatcher, ClipboardWatcherContext,
    ContentFormat,
};
use tauri::{AppHandle, Emitter};
use twox_hash::XxHash64;

use crate::store::{RecordOutcome, Store};
use crate::types::{kind, NewEntry};

/// 密码管理器等标记的“隐蔽”剪贴板格式,出现即跳过记录。
/// Windows 为 1Password/Bitwarden 等的约定格式名;macOS 为 nspasteboard.org 约定 UTI。
const CONCEALED_FORMATS: [&str; 3] = [
    "Clipboard Viewer Ignore",
    "ExcludeClipboardContentFromMonitorProcessing",
    "org.nspasteboard.ConcealedType",
];
/// Windows 标准使用序列化 DWORD；兼容旧应用写入的 ASCII "0"。
const CAN_INCLUDE_IN_HISTORY_FORMAT: &str = "CanIncludeInClipboardHistory";

fn excludes_history(value: &[u8]) -> bool {
    value
        .get(..4)
        .is_some_and(|bytes| bytes == 0_u32.to_le_bytes())
        || value == b"0"
}

pub const HISTORY_CHANGED_EVENT: &str = "clipboard://history-changed";

pub struct Recorder {
    ctx: ClipboardContext,
    app: AppHandle,
    store: Arc<Mutex<Store>>,
}

impl Recorder {
    fn new(app: AppHandle, store: Arc<Mutex<Store>>) -> clipboard_rs::Result<Self> {
        Ok(Self {
            ctx: ClipboardContext::new()?,
            app,
            store,
        })
    }
}

impl ClipboardHandler for Recorder {
    fn on_clipboard_change(&mut self) {
        if let Err(err) = self.handle_change() {
            log::warn!("处理剪贴板变化失败: {err}");
        }
    }
}

impl Recorder {
    fn handle_change(&mut self) -> Result<(), Box<dyn std::error::Error>> {
        if self.is_concealed() {
            return Ok(());
        }
        let Some(entry) = self.read_entry() else {
            return Ok(());
        };
        {
            let mut store = self.store.lock().map_err(|_| "存储锁已中毒")?;
            match store.record(entry)? {
                RecordOutcome::Inserted(entry) => {
                    log::info!("记录剪贴板条目 id={} kind={}", entry.id, entry.kind)
                }
                RecordOutcome::UpdatedExisting(entry) => {
                    log::debug!("重复内容置顶 id={}", entry.id)
                }
            }
        }
        self.app.emit(HISTORY_CHANGED_EVENT, ())?;
        Ok(())
    }

    /// 检测密码管理器标记的隐蔽内容,此类内容不得入库
    fn is_concealed(&self) -> bool {
        let Ok(formats) = self.ctx.available_formats() else {
            return false;
        };
        if formats.iter().any(|format| {
            CONCEALED_FORMATS
                .iter()
                .any(|concealed| format.eq_ignore_ascii_case(concealed))
        }) {
            return true;
        }
        if formats
            .iter()
            .any(|format| format.eq_ignore_ascii_case(CAN_INCLUDE_IN_HISTORY_FORMAT))
        {
            if let Ok(value) = self.ctx.get_buffer(CAN_INCLUDE_IN_HISTORY_FORMAT) {
                if excludes_history(&value) {
                    return true;
                }
            }
        }
        false
    }

    /// 按优先级采集当前剪贴板内容:文件列表 > 图片 > 文本(含富文本)
    fn read_entry(&self) -> Option<NewEntry> {
        if self.ctx.has(ContentFormat::Files) {
            if let Ok(files) = self.ctx.get_files() {
                if !files.is_empty() {
                    let joined = files.join("\u{0}");
                    return Some(NewEntry {
                        kind: kind::FILES,
                        text: None,
                        html: None,
                        rtf: None,
                        image_png: None,
                        files: Some(files),
                        content_hash: hash_parts(kind::FILES, &[joined.as_bytes()]),
                    });
                }
            }
        }
        if self.ctx.has(ContentFormat::Image) {
            if let Ok(image) = self.ctx.get_image() {
                if let Ok(png) = image.to_png() {
                    let bytes = png.get_bytes();
                    if !bytes.is_empty() {
                        return Some(NewEntry {
                            kind: kind::IMAGE,
                            text: None,
                            html: None,
                            rtf: None,
                            image_png: Some(bytes.to_vec()),
                            files: None,
                            content_hash: hash_parts(kind::IMAGE, &[bytes]),
                        });
                    }
                }
            }
        }
        let mut text = self.ctx.get_text().unwrap_or_default();
        let has_html = self.ctx.has(ContentFormat::Html);
        let has_rtf = self.ctx.has(ContentFormat::Rtf);
        if text.trim().is_empty() && !has_html && !has_rtf {
            return None;
        }
        let html = if has_html {
            self.ctx.get_html().ok().map(strip_cfhtml_header)
        } else {
            None
        };
        if text.trim().is_empty() {
            // 源应用只写了 HTML 没写纯文本时,从 HTML 提取文本兜底,
            // 供面板预览、搜索与回贴降级使用;已存条目的 text 不回填
            if let Some(html) = &html {
                text = html_to_text(html);
            }
        }
        let rtf = if has_rtf {
            self.ctx.get_rich_text().ok()
        } else {
            None
        };
        let entry_kind = if html.is_some() || rtf.is_some() {
            kind::RICH_TEXT
        } else {
            kind::TEXT
        };
        let mut parts: Vec<Vec<u8>> = Vec::with_capacity(3);
        if !text.is_empty() {
            parts.push(text.as_bytes().to_vec());
        }
        if let Some(html) = &html {
            parts.push(html.as_bytes().to_vec());
        }
        if let Some(rtf) = &rtf {
            parts.push(rtf.as_bytes().to_vec());
        }
        let refs: Vec<&[u8]> = parts.iter().map(|part| part.as_slice()).collect();
        Some(NewEntry {
            kind: entry_kind,
            text: if text.is_empty() { None } else { Some(text) },
            html,
            rtf,
            image_png: None,
            files: None,
            content_hash: hash_parts(entry_kind, &refs),
        })
    }
}

fn hash_parts(kind_value: i64, parts: &[&[u8]]) -> String {
    let mut hasher = XxHash64::with_seed(0);
    hasher.write(&kind_value.to_le_bytes());
    for part in parts {
        hasher.write(part);
        // 分隔符避免不同字段拼接产生歧义
        hasher.write(&[0xFF]);
    }
    format!("{:016x}", hasher.finish())
}

/// Windows CF_HTML 带有 "Version:...StartHTML:..." 头部,入库前剥离只留片段
fn strip_cfhtml_header(html: String) -> String {
    if let Some(index) = html.find("<") {
        if html.starts_with("Version:") {
            return html[index..].to_string();
        }
    }
    html
}

/// 从 HTML 片段提取纯文本预览:去标签、块级标签转换行、解码常用实体。
/// 只求覆盖剪贴板常见的简单标记,不做完整 HTML 解析。
pub(crate) fn html_to_text(html: &str) -> String {
    const BLOCK_TAGS: [&str; 16] = [
        "p",
        "div",
        "br",
        "li",
        "ul",
        "ol",
        "tr",
        "table",
        "blockquote",
        "pre",
        "hr",
        "h1",
        "h2",
        "h3",
        "h4",
        "h5",
    ];

    let mut out = String::with_capacity(html.len() / 2);
    let mut chars = html.chars().peekable();
    while let Some(ch) = chars.next() {
        match ch {
            '<' => {
                let mut tag = String::new();
                for tag_ch in chars.by_ref() {
                    if tag_ch == '>' {
                        break;
                    }
                    tag.push(tag_ch);
                }
                let name = tag
                    .trim_start_matches('/')
                    .chars()
                    .take_while(|c| c.is_ascii_alphanumeric())
                    .collect::<String>()
                    .to_ascii_lowercase();
                if BLOCK_TAGS.contains(&name.as_str()) {
                    out.push('\n');
                }
            }
            '&' => {
                let mut entity = String::new();
                let decoded = loop {
                    match chars.peek() {
                        Some(&';') => {
                            chars.next();
                            break decode_entity(&entity);
                        }
                        Some(&c)
                            if entity.len() < 10 && (c.is_ascii_alphanumeric() || c == '#') =>
                        {
                            entity.push(c);
                            chars.next();
                        }
                        _ => break None,
                    }
                };
                match decoded {
                    Some(c) => out.push(c),
                    // 非法/未识别实体按原文保留,不丢字符
                    None => {
                        out.push('&');
                        out.push_str(&entity);
                    }
                }
            }
            _ => out.push(ch),
        }
    }
    let mut text = String::with_capacity(out.len());
    let mut in_space = false;
    for ch in out.chars() {
        let is_space = ch == ' ' || ch == '\t' || ch == '\u{a0}';
        if is_space {
            // 连续空白收敛为单个空格,不吞换行
            if !in_space && !text.ends_with('\n') {
                text.push(' ');
            }
            in_space = true;
        } else {
            text.push(ch);
            in_space = false;
        }
    }
    let mut result = String::with_capacity(text.len());
    let mut newline_run = false;
    for ch in text.chars() {
        if ch == '\n' {
            if !newline_run {
                result.push(ch);
            }
            newline_run = true;
        } else {
            newline_run = false;
            result.push(ch);
        }
    }
    result.trim().to_string()
}

/// 解码剪贴板 HTML 中最常见的实体;不认识的返回 None,由调用方保留原文
fn decode_entity(entity: &str) -> Option<char> {
    match entity {
        "amp" => return Some('&'),
        "lt" => return Some('<'),
        "gt" => return Some('>'),
        "quot" => return Some('"'),
        "apos" => return Some('\''),
        "nbsp" => return Some('\u{a0}'),
        _ => {}
    }
    if let Some(digits) = entity
        .strip_prefix("#x")
        .or_else(|| entity.strip_prefix("#X"))
    {
        char::from_u32(u32::from_str_radix(digits, 16).ok()?)
    } else if let Some(digits) = entity.strip_prefix('#') {
        char::from_u32(digits.parse::<u32>().ok()?)
    } else {
        None
    }
}

/// 启动剪贴板监听线程。失败只记日志,不阻断应用启动(仍可查看已有历史)。
pub fn spawn(app: AppHandle, store: Arc<Mutex<Store>>) {
    let recorder = match Recorder::new(app.clone(), store) {
        Ok(recorder) => recorder,
        Err(err) => {
            log::error!("剪贴板上下文初始化失败: {err}");
            return;
        }
    };
    match ClipboardWatcherContext::new() {
        Ok(mut watcher) => {
            watcher.add_handler(recorder);
            match std::thread::Builder::new()
                .name("clipboard-watcher".into())
                .spawn(move || watcher.start_watch())
            {
                Ok(_) => log::info!("剪贴板监听已启动"),
                Err(err) => log::error!("剪贴板监听线程启动失败: {err}"),
            }
        }
        Err(err) => log::error!("剪贴板 watcher 创建失败: {err}"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn history_privacy_flag_accepts_windows_dword() {
        assert!(excludes_history(&0_u32.to_le_bytes()));
        assert!(!excludes_history(&1_u32.to_le_bytes()));
        assert!(excludes_history(&[0; 8])); // GlobalAlloc 允许返回有尾部填充的缓冲区
        assert!(excludes_history(b"0"));
        assert!(!excludes_history(b"1"));
    }

    #[test]
    fn html_to_text_strips_tags_and_keeps_inline_text() {
        assert_eq!(html_to_text("<p>Hello <b>world</b></p>"), "Hello world");
    }

    #[test]
    fn html_to_text_decodes_entities() {
        assert_eq!(html_to_text("a&amp;b &lt;x&gt;"), "a&b <x>");
        assert_eq!(html_to_text("&#20013;&#x6587;"), "中文");
        assert_eq!(html_to_text("a&nbsp;b"), "a b");
    }

    #[test]
    fn html_to_text_keeps_unrecognized_entity_verbatim() {
        assert_eq!(html_to_text("&notanentity;"), "&notanentity;");
        assert_eq!(html_to_text("a & b"), "a & b");
    }

    #[test]
    fn html_to_text_breaks_lines_on_block_tags() {
        assert_eq!(html_to_text("one<br>two</p><p>three"), "one\ntwo\nthree");
        assert_eq!(
            html_to_text("<ul><li>alpha</li><li>beta</li></ul>"),
            "alpha\nbeta"
        );
    }

    #[test]
    fn html_to_text_collapses_whitespace() {
        assert_eq!(html_to_text("<p>  a   b  </p>"), "a b");
        assert_eq!(html_to_text("a\n\n\n\nb"), "a\nb");
    }
}
