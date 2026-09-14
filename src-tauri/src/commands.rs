use std::sync::{Arc, Mutex};

use clipboard_rs::common::RustImage;
use clipboard_rs::{Clipboard, ClipboardContext, RustImageData};
use tauri::State;

use crate::store::{Store, HISTORY_LIMIT};
use crate::types::{kind, ClipboardEntry};

pub struct AppState {
    pub store: Arc<Mutex<Store>>,
}

const MAX_LIST_LIMIT: i64 = 1000;

#[tauri::command]
pub fn list_history(
    state: State<'_, AppState>,
    limit: Option<i64>,
) -> Result<Vec<ClipboardEntry>, String> {
    let limit = limit.unwrap_or(HISTORY_LIMIT).clamp(1, MAX_LIST_LIMIT);
    let store = lock_store(&state)?;
    store.list_recent(limit).map_err(|err| err.to_string())
}

#[tauri::command]
pub fn copy_entry(state: State<'_, AppState>, id: i64) -> Result<(), String> {
    if id <= 0 {
        return Err(format!("非法的条目 id: {id}"));
    }
    let entry = {
        let store = lock_store(&state)?;
        store
            .get(id)
            .map_err(|err| err.to_string())?
            .ok_or_else(|| format!("条目不存在: {id}"))?
    };
    let ctx = ClipboardContext::new().map_err(|err| format!("打开剪贴板失败: {err}"))?;
    match entry.kind {
        kind::FILES => {
            let files = entry.files.unwrap_or_default();
            if files.is_empty() {
                return Err("文件条目内容为空".into());
            }
            ctx.set_files(files)
                .map_err(|err| format!("写回文件列表失败: {err}"))
        }
        kind::IMAGE => {
            let blob_path = entry.blob_path.as_deref().ok_or("图片条目缺少文件路径")?;
            let bytes =
                std::fs::read(blob_path).map_err(|err| format!("读取图片文件失败: {err}"))?;
            let image =
                RustImageData::from_bytes(&bytes).map_err(|err| format!("解析图片失败: {err}"))?;
            ctx.set_image(image)
                .map_err(|err| format!("写回图片失败: {err}"))
        }
        kind::RICH_TEXT => {
            if let Some(html) = entry.html {
                match ctx.set_html(html) {
                    Ok(()) => Ok(()),
                    Err(err) => {
                        log::warn!("写回 HTML 失败,降级为纯文本: {err}");
                        let text = entry.text.unwrap_or_default();
                        ctx.set_text(text)
                            .map_err(|err| format!("写回纯文本失败: {err}"))
                    }
                }
            } else {
                let text = entry.text.ok_or("富文本条目无文本内容")?;
                ctx.set_text(text)
                    .map_err(|err| format!("写回纯文本失败: {err}"))
            }
        }
        kind::TEXT => {
            let text = entry.text.ok_or("文本条目无内容")?;
            ctx.set_text(text)
                .map_err(|err| format!("写回文本失败: {err}"))
        }
        unknown => Err(format!("未知条目类型: {unknown}")),
    }
}

fn lock_store<'a>(
    state: &'a State<'_, AppState>,
) -> Result<std::sync::MutexGuard<'a, Store>, String> {
    state.store.lock().map_err(|_| "存储锁已中毒".to_string())
}
