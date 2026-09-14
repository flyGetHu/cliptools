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
/// Windows 上密码管理器还会写该格式,值为 "0" 表示不得进入剪贴板历史
const CAN_INCLUDE_IN_HISTORY_FORMAT: &str = "CanIncludeInClipboardHistory";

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
                if value.as_slice() == b"0" {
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
        let text = self.ctx.get_text().unwrap_or_default();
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
