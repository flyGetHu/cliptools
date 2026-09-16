use std::sync::{Arc, Mutex};

use clipboard_rs::common::RustImage;
use clipboard_rs::{Clipboard, ClipboardContext, RustImageData};
use tauri::{AppHandle, Emitter, State};

use crate::settings::{ClipboardPasteGesture, SettingsStore};
use crate::store::{Store, HISTORY_LIMIT};
use crate::types::{kind, ClipboardEntry, HistoryCategory, HistoryPage};

pub struct AppState {
    pub store: Arc<Mutex<Store>>,
    pub settings: Arc<SettingsStore>,
}

const MAX_LIST_LIMIT: i64 = 1000;

#[tauri::command]
pub fn history_page(
    state: State<'_, AppState>,
    query: String,
    category: HistoryCategory,
    offset: i64,
    limit: i64,
) -> Result<HistoryPage, String> {
    lock_store(&state)?
        .history_page(
            limit.clamp(1, MAX_LIST_LIMIT),
            offset.max(0),
            &query,
            category,
        )
        .map_err(|e| e.to_string())
}

#[tauri::command]
pub fn list_history(
    state: State<'_, AppState>,
    limit: Option<i64>,
    query: Option<String>,
) -> Result<Vec<ClipboardEntry>, String> {
    let limit = limit.unwrap_or(HISTORY_LIMIT).clamp(1, MAX_LIST_LIMIT);
    let store = lock_store(&state)?;
    match query.filter(|q| !q.trim().is_empty()) {
        Some(query) => store.search_recent(limit, &query),
        None => store.list_recent(limit),
    }
    .map_err(|err| err.to_string())
}

#[tauri::command]
pub fn history_detail(state: State<'_, AppState>, id: i64) -> Result<ClipboardEntry, String> {
    let mut entry = load_entry(&state, id)?;
    if entry
        .text
        .as_ref()
        .is_none_or(|text| text.trim().is_empty())
    {
        entry.text = entry.html.as_deref().map(crate::watcher::html_to_text);
    }
    entry.html = None;
    entry.rtf = None;
    Ok(entry)
}

#[tauri::command]
pub fn delete_entry(app: AppHandle, state: State<'_, AppState>, id: i64) -> Result<(), String> {
    if id <= 0 {
        return Err(format!("非法的条目 id: {id}"));
    }
    lock_store(&state)?
        .delete(id)
        .map_err(|err| err.to_string())?;
    let _ = app.emit("clipboard://history-changed", ());
    Ok(())
}

#[tauri::command]
pub fn clear_history(app: AppHandle, state: State<'_, AppState>) -> Result<(), String> {
    lock_store(&state)?
        .clear_unpinned()
        .map_err(|err| err.to_string())?;
    let _ = app.emit("clipboard://history-changed", ());
    Ok(())
}

#[tauri::command]
pub fn toggle_pin(state: State<'_, AppState>, id: i64) -> Result<ClipboardEntry, String> {
    if id <= 0 {
        return Err(format!("非法的条目 id: {id}"));
    }
    let store = lock_store(&state)?;
    store
        .toggle_pin(id)
        .map_err(|err| err.to_string())?
        .ok_or_else(|| format!("条目不存在: {id}"))
}

#[tauri::command]
pub async fn get_hotkeys(app: AppHandle) -> Result<Vec<crate::hotkey::HotkeyInfo>, String> {
    crate::hotkey::list(&app)
}

#[tauri::command]
pub fn get_clipboard_paste_gesture(
    state: State<'_, AppState>,
) -> Result<ClipboardPasteGesture, String> {
    Ok(state.settings.get()?.clipboard_paste_gesture)
}

#[tauri::command]
pub fn set_clipboard_paste_gesture(
    state: State<'_, AppState>,
    gesture: ClipboardPasteGesture,
) -> Result<(), String> {
    state.settings.set_clipboard_paste_gesture(gesture)
}

#[tauri::command]
pub async fn begin_hotkey_record(app: AppHandle, plugin_id: String) -> Result<(), String> {
    crate::hotkey::begin_record(&app, &plugin_id)
}

#[tauri::command]
pub async fn commit_hotkey_record(
    app: AppHandle,
    plugin_id: String,
    shortcut: String,
) -> Result<(), String> {
    crate::hotkey::commit_record(&app, &plugin_id, &shortcut)
}

#[tauri::command]
pub async fn cancel_hotkey_record(app: AppHandle) -> Result<(), String> {
    crate::hotkey::cancel_record(&app)
}

#[tauri::command]
pub fn copy_entry(state: State<'_, AppState>, id: i64) -> Result<(), String> {
    let entry = load_entry(&state, id)?;
    write_entry_to_clipboard(&entry)
}

/// 粘贴回原应用:写剪贴板 → 隐藏面板 → 等焦点回原应用 → 模拟 Ctrl+V。
/// async:内含窗口操作与焦点等待,须离开主线程(paste_back 模块)。
#[tauri::command]
pub async fn paste_entry(
    app: AppHandle,
    state: State<'_, AppState>,
    id: i64,
) -> Result<(), String> {
    let entry = load_entry(&state, id)?;
    write_entry_to_clipboard(&entry)?;
    crate::paste_back::paste_to_previous_app(&app).await
}

fn load_entry(state: &State<'_, AppState>, id: i64) -> Result<ClipboardEntry, String> {
    if id <= 0 {
        return Err(format!("非法的条目 id: {id}"));
    }
    let store = lock_store(state)?;
    store
        .get(id)
        .map_err(|err| err.to_string())?
        .ok_or_else(|| format!("条目不存在: {id}"))
}

/// 按条目类型把内容写回系统剪贴板(文件列表/图片/富文本/纯文本)
fn write_entry_to_clipboard(entry: &ClipboardEntry) -> Result<(), String> {
    let ctx = ClipboardContext::new().map_err(|err| format!("打开剪贴板失败: {err}"))?;
    match entry.kind {
        kind::FILES => {
            let files = entry.files.clone().unwrap_or_default();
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
        kind::RICH_TEXT => write_rich_contents(rich_contents(entry)?),
        kind::TEXT => {
            let text = entry.text.as_deref().ok_or("文本条目无内容")?;
            ctx.set_text(text.to_string())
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

/// 恢复所有已保存的富文本格式，不因 HTML 缺失而丢弃 RTF。
fn rich_contents(entry: &ClipboardEntry) -> Result<Vec<clipboard_rs::ClipboardContent>, String> {
    use clipboard_rs::ClipboardContent;
    let mut contents = Vec::new();
    if let Some(text) = &entry.text {
        contents.push(ClipboardContent::Text(text.clone()));
    }
    if let Some(html) = &entry.html {
        contents.push(ClipboardContent::Html(html.clone()));
    }
    if let Some(rtf) = &entry.rtf {
        contents.push(ClipboardContent::Rtf(rtf.clone()));
    }
    if contents.is_empty() {
        return Err("富文本条目无可恢复内容".into());
    }
    Ok(contents)
}

/// 一次会话写完全部格式，避免多次清空造成格式丢失及重复历史。
#[cfg(target_os = "windows")]
fn write_rich_contents(contents: Vec<clipboard_rs::ClipboardContent>) -> Result<(), String> {
    use clipboard_rs::ClipboardContent;
    let _clip =
        clipboard_win::Clipboard::new_attempts(10).map_err(|e| format!("打开剪贴板失败: {e}"))?;
    clipboard_win::empty().map_err(|e| e.to_string())?;
    for content in contents {
        match content {
            ClipboardContent::Text(text) => {
                clipboard_win::set(clipboard_win::formats::Unicode, &text)
                    .map_err(|e| e.to_string())?
            }
            ClipboardContent::Html(html) => {
                let format = clipboard_win::formats::Html::new().ok_or("注册 HTML 格式失败")?;
                clipboard_win::set(format, &html).map_err(|e| e.to_string())?;
            }
            ClipboardContent::Rtf(rtf) => {
                let format = clipboard_win::register_format("Rich Text Format")
                    .ok_or("注册 RTF 格式失败")?;
                let mut bytes = rtf.into_bytes();
                if bytes.last() != Some(&0) {
                    bytes.push(0);
                }
                clipboard_win::raw::set_without_clear(format.get(), &bytes)
                    .map_err(|e| e.to_string())?;
            }
            _ => return Err("不支持的富文本格式".into()),
        }
    }
    Ok(())
}

#[cfg(target_os = "macos")]
fn write_rich_contents(contents: Vec<clipboard_rs::ClipboardContent>) -> Result<(), String> {
    ClipboardContext::new()
        .map_err(|e| e.to_string())?
        .set(contents)
        .map_err(|e| format!("恢复富文本失败: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn rich_restore_preserves_rtf_with_and_without_html_or_plain_text() {
        use clipboard_rs::ClipboardContent;
        let mut entry = ClipboardEntry {
            id: 1,
            kind: kind::RICH_TEXT,
            text: None,
            text_length: None,
            html: None,
            rtf: Some("{\\rtf1 hello}".into()),
            blob_path: None,
            files: None,
            pinned: false,
            created_at: 0,
        };
        assert!(matches!(
            &rich_contents(&entry).unwrap()[0],
            ClipboardContent::Rtf(_)
        ));
        entry.text = Some("hello".into());
        entry.html = Some("<b>hello</b>".into());
        let contents = rich_contents(&entry).unwrap();
        assert!(matches!(
            &contents[..],
            [
                ClipboardContent::Text(_),
                ClipboardContent::Html(_),
                ClipboardContent::Rtf(_)
            ]
        ));
    }
}
