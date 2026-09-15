use std::sync::{Arc, Mutex};

use clipboard_rs::common::RustImage;
use clipboard_rs::{Clipboard, ClipboardContext, RustImageData};
use tauri::{AppHandle, State};

use crate::settings::SettingsStore;
use crate::store::{Store, HISTORY_LIMIT};
use crate::types::{kind, ClipboardEntry};

pub struct AppState {
    pub store: Arc<Mutex<Store>>,
    pub settings: Arc<SettingsStore>,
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
pub fn get_hotkey(state: State<'_, AppState>) -> Result<String, String> {
    state.settings.get().map(|settings| settings.hotkey)
}

/// 进入快捷键录制:临时注销当前快捷键,避免录制时按原键把面板藏掉
#[tauri::command]
pub fn begin_hotkey_record(app: AppHandle, state: State<'_, AppState>) -> Result<(), String> {
    let current = state.settings.get()?.hotkey;
    crate::hotkey::unregister(&app, &current)
}

/// 提交新快捷键:注册失败自动回滚原键并返回错误;成功后持久化。
/// 持久化失败同样回滚注册,保证内存/磁盘/系统注册三者一致。
#[tauri::command]
pub fn commit_hotkey_record(
    app: AppHandle,
    state: State<'_, AppState>,
    shortcut: String,
) -> Result<String, String> {
    crate::hotkey::validate(&shortcut)?;
    let current = state.settings.get()?.hotkey;
    crate::hotkey::register(&app, &shortcut).map_err(|err| {
        let _ = rollback(&app, &current);
        format!("快捷键 {shortcut} 注册失败,可能被其他应用占用:{err}")
    })?;
    if let Err(err) = state.settings.set_hotkey(shortcut.clone()) {
        let _ = rollback(&app, &current);
        return Err(err);
    }
    log::info!("全局快捷键已更新为 {shortcut}");
    Ok(shortcut)
}

/// 取消录制:恢复注册原快捷键
#[tauri::command]
pub fn cancel_hotkey_record(app: AppHandle, state: State<'_, AppState>) -> Result<(), String> {
    let current = state.settings.get()?.hotkey;
    crate::hotkey::register(&app, &current)
}

fn rollback(app: &AppHandle, original: &str) -> Result<(), String> {
    match crate::hotkey::register(app, original) {
        Ok(()) => Ok(()),
        Err(err) => {
            log::error!("回滚原快捷键 {original} 注册失败: {err}");
            Err(err)
        }
    }
}

#[tauri::command]
pub fn copy_entry(state: State<'_, AppState>, id: i64) -> Result<(), String> {
    let entry = load_entry(&state, id)?;
    write_entry_to_clipboard(&entry)
}

/// 双击/Enter 粘贴回原应用:写剪贴板 → 隐藏面板 → 等焦点回原应用 → 模拟 Ctrl+V。
/// async:内含窗口操作与焦点等待,须离开主线程(paste_back 模块)。
#[tauri::command]
pub async fn paste_entry(
    app: AppHandle,
    state: State<'_, AppState>,
    id: i64,
) -> Result<(), String> {
    let entry = load_entry(&state, id)?;
    write_entry_to_clipboard(&entry)?;
    crate::paste_back::paste_to_previous_app(&app)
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
        kind::RICH_TEXT => {
            let Some(html) = entry.html.as_deref() else {
                let text = entry.text.as_deref().ok_or("富文本条目无文本内容")?;
                return ctx
                    .set_text(text.to_string())
                    .map_err(|err| format!("写回纯文本失败: {err}"));
            };
            ctx.set_html(html.to_string())
                .map_err(|err| format!("写回 HTML 失败: {err}"))?;
            // set_html 只写 CF_HTML 单格式,补一份纯文本,
            // 供记事本等只认文本的目标应用粘贴
            if let Some(text) = entry.text.as_deref().filter(|text| !text.is_empty()) {
                if let Err(err) = append_text_format(text) {
                    log::warn!("补写纯文本格式失败(HTML 已写入): {err}");
                }
            }
            Ok(())
        }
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

/// 在不清空剪贴板的前提下追加 CF_UNICODETEXT,与 set_html 写入的 CF_HTML 共存。
/// clipboard-rs 的 set_* 每次都会清空重写,无法组合多格式,故直接用其底层 crate。
#[cfg(target_os = "windows")]
fn append_text_format(text: &str) -> Result<(), String> {
    let _clip = clipboard_win::Clipboard::new_attempts(10)
        .map_err(|code| format!("打开剪贴板失败: {code}"))?;
    clipboard_win::set(clipboard_win::formats::Unicode, text)
        .map_err(|code| format!("写入失败: {code}"))
}

/// macOS 侧多格式写回待原生适配需要时再做,当前维持只写 HTML 的现状
#[cfg(not(target_os = "windows"))]
fn append_text_format(_text: &str) -> Result<(), String> {
    Ok(())
}
