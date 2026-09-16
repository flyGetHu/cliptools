use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use rusqlite::{functions::FunctionFlags, params, Connection, OptionalExtension, Row};

use crate::types::{ClipboardEntry, HistoryCategory, HistoryPage, NewEntry};
use crate::watcher::html_to_text;

/// 历史条数上限,超出后按时间淘汰最旧的未收藏条目
pub const HISTORY_LIMIT: i64 = 500;

/// 列表回传前端的单字段预览长度上限(字符数);全文仍存库,回贴走 get()
const PREVIEW_CHARS: usize = 500;
const MATCH_QUERY: &str = "(?1 = '' OR instr(unicode_lower(coalesce(text, '')), unicode_lower(?1)) > 0
    OR EXISTS (SELECT 1 FROM json_each(coalesce(files, '[]')) AS file WHERE instr(unicode_lower(file.value), unicode_lower(?1)) > 0))";
const MATCH_CATEGORY: &str =
    "(?2 = 'all' OR (?2 = 'star' AND pinned = 1) OR (?2 = 'text' AND kind IN (1, 2))
    OR (?2 = 'image' AND kind = 3) OR (?2 = 'file' AND kind = 4))";

pub struct Store {
    conn: Connection,
    blobs_dir: PathBuf,
}

#[derive(Debug)]
pub enum StoreError {
    Db(rusqlite::Error),
    Io(std::io::Error),
    Json(serde_json::Error),
}

impl std::fmt::Display for StoreError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            StoreError::Db(err) => write!(f, "数据库错误: {err}"),
            StoreError::Io(err) => write!(f, "文件错误: {err}"),
            StoreError::Json(err) => write!(f, "序列化错误: {err}"),
        }
    }
}

impl std::error::Error for StoreError {}

impl From<rusqlite::Error> for StoreError {
    fn from(err: rusqlite::Error) -> Self {
        StoreError::Db(err)
    }
}

impl From<std::io::Error> for StoreError {
    fn from(err: std::io::Error) -> Self {
        StoreError::Io(err)
    }
}

impl From<serde_json::Error> for StoreError {
    fn from(err: serde_json::Error) -> Self {
        StoreError::Json(err)
    }
}

pub enum RecordOutcome {
    Inserted(ClipboardEntry),
    /// 同内容重复复制,已有条目被置顶
    UpdatedExisting(ClipboardEntry),
}

fn now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or_default()
}

/// 超长文本截断为预览并追加省略号;恰好等于上限不截
fn truncate_preview(text: Option<String>) -> Option<String> {
    let text = text?;
    match text.char_indices().nth(PREVIEW_CHARS) {
        None => Some(text),
        Some((idx, _)) => Some(format!("{}…", &text[..idx])),
    }
}

/// 列表预览文本:优先正文;正文缺失的存量富文本条目(源应用只写了 HTML)
/// 去标签兜底,避免整行空白
fn search_preview(text: &str, query: &str) -> String {
    let position = if query.is_empty() {
        None
    } else {
        text.to_lowercase().find(&query.to_lowercase())
    };
    let mut folded_bytes = 0;
    let match_char = position
        .map(|position| {
            text.chars()
                .take_while(|ch| {
                    let before = folded_bytes;
                    folded_bytes += ch.to_lowercase().map(char::len_utf8).sum::<usize>();
                    before < position
                })
                .count()
        })
        .unwrap_or(0);
    let start = match_char.saturating_sub(60);
    let snippet: String = text.chars().skip(start).take(PREVIEW_CHARS + 1).collect();
    let snippet = truncate_preview(Some(snippet)).unwrap_or_default();
    if start > 0 {
        format!("…{snippet}")
    } else {
        snippet
    }
}

fn map_entry(row: &Row<'_>) -> rusqlite::Result<ClipboardEntry> {
    let files_json: Option<String> = row.get("files")?;
    let files = match files_json {
        Some(json) => serde_json::from_str(&json).map(Some).map_err(|err| {
            // files 列在 SELECT 中的序号为 6(id..created_at 共 8 列)
            rusqlite::Error::FromSqlConversionFailure(6, rusqlite::types::Type::Text, Box::new(err))
        })?,
        None => None,
    };
    Ok(ClipboardEntry {
        id: row.get("id")?,
        kind: row.get("kind")?,
        text: row.get("text")?,
        text_length: row.get("text_length")?,
        html: row.get("html")?,
        rtf: row.get("rtf")?,
        blob_path: row.get("blob_path")?,
        files,
        pinned: row.get::<_, i64>("pinned")? != 0,
        created_at: row.get("created_at")?,
    })
}

impl Store {
    pub fn open(data_dir: &Path) -> Result<Self, StoreError> {
        let blobs_dir = data_dir.join("blobs");
        fs::create_dir_all(&blobs_dir)?;
        let conn = Connection::open(data_dir.join("cliptools.db"))?;
        let flags = FunctionFlags::SQLITE_UTF8 | FunctionFlags::SQLITE_DETERMINISTIC;
        conn.create_scalar_function("unicode_lower", 1, flags, |ctx| {
            Ok(ctx.get_raw(0).as_str()?.to_lowercase())
        })?;
        conn.create_scalar_function("history_preview", 2, flags, |ctx| {
            Ok(search_preview(
                ctx.get_raw(0).as_str()?,
                ctx.get_raw(1).as_str()?,
            ))
        })?;
        conn.execute_batch(
            "CREATE TABLE IF NOT EXISTS clipboard_entries (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                kind INTEGER NOT NULL,
                text TEXT,
                html TEXT,
                rtf TEXT,
                blob_path TEXT,
                files TEXT,
                content_hash TEXT NOT NULL,
                created_at INTEGER NOT NULL,
                pinned INTEGER NOT NULL DEFAULT 0
            );
            CREATE INDEX IF NOT EXISTS idx_entries_hash ON clipboard_entries(content_hash);
            CREATE INDEX IF NOT EXISTS idx_entries_created ON clipboard_entries(created_at DESC);
            PRAGMA journal_mode = WAL;",
        )?;
        let store = Self { conn, blobs_dir };
        // 旧版只保存 HTML 的条目补齐可见正文；保留原 HTML 用于富格式回贴。
        let ids = {
            let mut stmt = store.conn.prepare(
                "SELECT id FROM clipboard_entries WHERE (text IS NULL OR trim(text) = '') AND html IS NOT NULL",
            )?;
            let rows = stmt.query_map([], |row| row.get::<_, i64>(0))?;
            rows.collect::<Result<Vec<_>, _>>()?
        };
        for id in ids {
            let html: String = store.conn.query_row(
                "SELECT html FROM clipboard_entries WHERE id = ?1",
                params![id],
                |row| row.get(0),
            )?;
            store.conn.execute(
                "UPDATE clipboard_entries SET text = ?1 WHERE id = ?2",
                params![html_to_text(&html), id],
            )?;
        }
        Ok(store)
    }

    pub fn record(&mut self, mut entry: NewEntry) -> Result<RecordOutcome, StoreError> {
        if entry
            .text
            .as_ref()
            .is_none_or(|text| text.trim().is_empty())
        {
            entry.text = entry.html.as_deref().map(html_to_text);
        }
        let now = now_ms();
        let existing: Option<i64> = self
            .conn
            .query_row(
                "SELECT id FROM clipboard_entries WHERE content_hash = ?1",
                params![entry.content_hash],
                |row| row.get(0),
            )
            .optional()?;

        let mut blob_path: Option<String> = None;
        if let Some(png) = &entry.image_png {
            // 图片以内容 hash 为文件名,重复内容覆写无害
            let path = self.blobs_dir.join(format!("{}.png", entry.content_hash));
            fs::write(&path, png)?;
            blob_path = Some(path.to_string_lossy().into_owned());
        }

        match existing {
            Some(id) => {
                self.conn.execute(
                    "UPDATE clipboard_entries SET created_at = ?1 WHERE id = ?2",
                    params![now, id],
                )?;
                let entry = self
                    .get(id)?
                    .ok_or_else(|| StoreError::Db(rusqlite::Error::QueryReturnedNoRows))?;
                Ok(RecordOutcome::UpdatedExisting(entry))
            }
            None => {
                let files_json = match &entry.files {
                    Some(files) => Some(serde_json::to_string(files)?),
                    None => None,
                };
                self.conn.execute(
                    "INSERT INTO clipboard_entries
                        (kind, text, html, rtf, blob_path, files, content_hash, created_at)
                     VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)",
                    params![
                        entry.kind,
                        entry.text,
                        entry.html,
                        entry.rtf,
                        blob_path,
                        files_json,
                        entry.content_hash,
                        now
                    ],
                )?;
                let id = self.conn.last_insert_rowid();
                self.enforce_limit(HISTORY_LIMIT)?;
                let entry = self
                    .get(id)?
                    .ok_or_else(|| StoreError::Db(rusqlite::Error::QueryReturnedNoRows))?;
                Ok(RecordOutcome::Inserted(entry))
            }
        }
    }

    /// 面板列表查询:只回传有界预览——text 截断到 [`PREVIEW_CHARS`],
    /// html/rtf 不回传(HTML 正文在入库时兜底进 text;
    /// 二者全文仅回贴需要,走 [`Store::get`] 取)。
    /// 大条目全文进 IPC/前端 DOM 会导致内存与卡顿失控,见性能基线测试。
    pub fn list_recent(&self, limit: i64) -> Result<Vec<ClipboardEntry>, StoreError> {
        self.search_recent(limit, "")
    }

    pub fn search_recent(
        &self,
        limit: i64,
        query: &str,
    ) -> Result<Vec<ClipboardEntry>, StoreError> {
        Ok(self
            .history_page(limit, 0, query, HistoryCategory::All)?
            .entries)
    }

    pub fn history_page(
        &self,
        limit: i64,
        offset: i64,
        query: &str,
        category: HistoryCategory,
    ) -> Result<HistoryPage, StoreError> {
        let query = query.trim();
        let (total, favorite_count) = self.conn.query_row(
            &format!("SELECT coalesce(sum(CASE WHEN {MATCH_CATEGORY} THEN 1 ELSE 0 END), 0), coalesce(sum(pinned), 0) FROM clipboard_entries WHERE {MATCH_QUERY}"),
            params![query, category.as_str()], |row| Ok((row.get(0)?, row.get(1)?))
        )?;
        let mut stmt = self.conn.prepare(&format!(
            "SELECT id, kind, CASE WHEN text IS NULL THEN NULL ELSE history_preview(text, ?1) END as text,
                    NULL as html, NULL as rtf, blob_path, files, pinned, created_at,
                    length(nullif(text, '')) as text_length
             FROM clipboard_entries WHERE {MATCH_QUERY} AND {MATCH_CATEGORY}
             ORDER BY created_at DESC, id DESC LIMIT ?3 OFFSET ?4"
        ))?;
        let rows = stmt.query_map(params![query, category.as_str(), limit, offset], map_entry)?;
        Ok(HistoryPage {
            entries: rows.collect::<Result<Vec<_>, _>>()?,
            total,
            favorite_count,
        })
    }

    pub fn get(&self, id: i64) -> Result<Option<ClipboardEntry>, StoreError> {
        let entry = self
            .conn
            .query_row(
                "SELECT id, kind, text, html, rtf, blob_path, files, pinned, created_at,
                        length(nullif(text, '')) as text_length
                 FROM clipboard_entries WHERE id = ?1",
                params![id],
                map_entry,
            )
            .optional()?;
        Ok(entry)
    }

    /// 翻转条目的收藏标记,返回最新条目;条目不存在返回 None
    pub fn toggle_pin(&self, id: i64) -> Result<Option<ClipboardEntry>, StoreError> {
        let changed = self.conn.execute(
            "UPDATE clipboard_entries SET pinned = 1 - pinned WHERE id = ?1",
            params![id],
        )?;
        if changed == 0 {
            return Ok(None);
        }
        self.get(id)
    }

    /// 只删除历史及应用保存的图片副本，绝不删除文件条目指向的原文件。
    pub fn delete(&self, id: i64) -> Result<bool, StoreError> {
        let blob: Option<Option<String>> = self
            .conn
            .query_row(
                "SELECT blob_path FROM clipboard_entries WHERE id = ?1",
                params![id],
                |row| row.get(0),
            )
            .optional()?;
        let Some(blob_path) = blob else {
            return Ok(false);
        };
        self.conn
            .execute("DELETE FROM clipboard_entries WHERE id = ?1", params![id])?;
        if let Some(path) = blob_path {
            // 即使数据库中的路径损坏，也不能越过应用的 blobs 目录。
            if let (Ok(path), Ok(root)) =
                (fs::canonicalize(path), fs::canonicalize(&self.blobs_dir))
            {
                if path.parent() == Some(root.as_path()) {
                    if let Err(err) = fs::remove_file(&path) {
                        log::warn!("清理图片副本失败 {}: {err}", path.display());
                    }
                }
            }
        }
        Ok(true)
    }

    pub fn clear_unpinned(&mut self) -> Result<(), StoreError> {
        self.enforce_limit(0)
    }

    /// 淘汰超出保留数量的最旧未收藏条目,同时清理其 blob 文件
    fn enforce_limit(&mut self, keep: i64) -> Result<(), StoreError> {
        let victims: Vec<i64> = {
            let mut stmt = self.conn.prepare(
                "SELECT id FROM clipboard_entries
                 WHERE pinned = 0
                 ORDER BY created_at DESC, id DESC
                 LIMIT -1 OFFSET ?1",
            )?;
            let rows = stmt.query_map(params![keep], |row| row.get(0))?;
            rows.collect::<Result<Vec<_>, _>>()?
        };
        for id in victims {
            self.delete(id)?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::types::kind;
    use std::thread::sleep;
    use std::time::Duration;

    #[test]
    fn search_matches_unicode_case_in_text_and_file_paths() {
        let mut store = temp_store("unicode-search");
        store.record(text_entry("ÄPFEL Ελληνικά 中文")).unwrap();
        assert_eq!(store.search_recent(10, "äpfel").unwrap().len(), 1);
        let mut file = text_entry("file");
        file.kind = kind::FILES;
        file.text = None;
        file.files = Some(vec!["C:/文档/ÄPFEL.txt".into()]);
        store.record(file).unwrap();
        assert_eq!(store.search_recent(10, "äpfel.txt").unwrap().len(), 1);
    }

    #[test]
    fn favorites_are_filtered_before_paging_and_all_remain_reachable() {
        let store = temp_store("favorites-page");
        for i in 0..1100 {
            store.conn.execute("INSERT INTO clipboard_entries(kind,text,content_hash,created_at,pinned) VALUES (1,?1,?1,?2,?3)", params![format!("entry-{i}"), i, i < 600]).unwrap();
        }
        let mut ids = std::collections::HashSet::new();
        for offset in (0..600).step_by(60) {
            let page = store
                .history_page(60, offset, "", HistoryCategory::Star)
                .unwrap();
            assert_eq!(page.total, 600);
            assert_eq!(page.favorite_count, 600);
            for entry in page.entries {
                assert!(entry.pinned);
                assert!(ids.insert(entry.id));
            }
        }
        assert_eq!(ids.len(), 600);
        assert!(ids.contains(&1));
        let filtered = store
            .history_page(60, 0, "entry-599", HistoryCategory::Star)
            .unwrap();
        assert_eq!(filtered.total, 1);
    }

    #[test]
    fn long_search_preview_shows_match_without_changing_full_content() {
        let mut store = temp_store("match-preview");
        let text = format!("{}ÄPFEL{}", "前".repeat(800), "后".repeat(800));
        store.record(text_entry(&text)).unwrap();
        let page = store
            .history_page(60, 0, "äpfel", HistoryCategory::Text)
            .unwrap();
        let entry = &page.entries[0];
        let preview = entry.text.as_ref().unwrap();
        assert!(preview.contains("ÄPFEL"));
        assert!(preview.chars().count() <= PREVIEW_CHARS + 2);
        assert_eq!(store.get(entry.id).unwrap().unwrap().text, Some(text));
    }

    fn temp_store(tag: &str) -> Store {
        let dir = std::env::temp_dir().join(format!("cliptools-test-{tag}-{}", now_ms()));
        Store::open(&dir).expect("open temp store")
    }

    fn text_entry(text: &str) -> NewEntry {
        NewEntry {
            kind: kind::TEXT,
            text: Some(text.to_string()),
            html: None,
            rtf: None,
            image_png: None,
            files: None,
            content_hash: format!("hash-{text}"),
        }
    }

    #[test]
    fn record_inserts_then_dedup_bumps() {
        let mut store = temp_store("dedup");
        match store.record(text_entry("a")).expect("record first") {
            RecordOutcome::Inserted(entry) => assert_eq!(entry.text.as_deref(), Some("a")),
            _ => panic!("首次记录应为新增"),
        }
        match store.record(text_entry("a")).expect("record dup") {
            RecordOutcome::UpdatedExisting(_) => {}
            _ => panic!("重复内容应置顶已有条目"),
        }
        assert_eq!(store.list_recent(10).expect("list").len(), 1);
    }

    #[test]
    fn list_orders_by_recency() {
        let mut store = temp_store("order");
        store.record(text_entry("old")).expect("record old");
        sleep(Duration::from_millis(5));
        store.record(text_entry("new")).expect("record new");
        let list = store.list_recent(10).expect("list");
        assert_eq!(list.len(), 2);
        assert_eq!(list[0].text.as_deref(), Some("new"));
    }

    #[test]
    fn enforce_limit_trims_oldest_and_cleans_blob() {
        let mut store = temp_store("trim");
        let png = vec![0x89, b'P', b'N', b'G', 1, 2, 3];
        let mut first = text_entry("e0");
        first.kind = kind::IMAGE;
        first.image_png = Some(png);
        first.content_hash = "hash-img".into();
        store.record(first).expect("record image");
        for i in 1..5 {
            store
                .record(text_entry(&format!("e{i}")))
                .expect("record text");
            sleep(Duration::from_millis(2));
        }
        store.enforce_limit(3).expect("enforce");

        let list = store.list_recent(10).expect("list");
        assert_eq!(list.len(), 3);
        assert!(
            list.iter().all(|entry| entry.kind != kind::IMAGE),
            "最旧的图片条目应被淘汰"
        );
        // 被淘汰图片的 blob 文件应已删除
        let remaining: Vec<_> = fs::read_dir(&store.blobs_dir)
            .expect("read blobs dir")
            .filter_map(|entry| entry.ok())
            .collect();
        assert!(remaining.is_empty(), "blob 目录应为空");
    }

    #[test]
    fn get_returns_entry_by_id() {
        let mut store = temp_store("get");
        match store.record(text_entry("hello")).expect("record") {
            RecordOutcome::Inserted(entry) => {
                let fetched = store.get(entry.id).expect("get").expect("exists");
                assert_eq!(fetched.text.as_deref(), Some("hello"));
            }
            _ => panic!("expected insert"),
        }
        assert!(store.get(9999).expect("get missing").is_none());
    }

    #[test]
    fn toggle_pin_flips_and_returns_entry() {
        let mut store = temp_store("pin");
        let id = match store.record(text_entry("pin me")).expect("record") {
            RecordOutcome::Inserted(entry) => entry.id,
            _ => panic!("expected insert"),
        };
        let entry = store.toggle_pin(id).expect("toggle").expect("exists");
        assert!(entry.pinned, "首次切换应收藏");
        let entry = store.toggle_pin(id).expect("toggle").expect("exists");
        assert!(!entry.pinned, "再次切换应取消收藏");
        assert!(store.toggle_pin(9999).expect("toggle missing").is_none());
    }

    #[test]
    fn enforce_limit_keeps_pinned_entries() {
        let mut store = temp_store("pin-trim");
        // 最旧的一条收藏,之后补 4 条未收藏
        let pinned_id = match store.record(text_entry("keep me")).expect("record") {
            RecordOutcome::Inserted(entry) => entry.id,
            _ => panic!("expected insert"),
        };
        store.toggle_pin(pinned_id).expect("pin").expect("exists");
        for i in 1..5 {
            store
                .record(text_entry(&format!("e{i}")))
                .expect("record text");
            sleep(Duration::from_millis(2));
        }
        store.enforce_limit(3).expect("enforce");

        let list = store.list_recent(10).expect("list");
        // 4 条未收藏保留最新 3 条,加 1 条收藏不被淘汰
        assert_eq!(list.len(), 4);
        assert!(
            list.iter().any(|entry| entry.id == pinned_id),
            "收藏条目不应被上限淘汰"
        );
    }

    #[test]
    fn list_recent_truncates_long_preview() {
        let mut store = temp_store("preview");
        let long = "x".repeat(PREVIEW_CHARS + 1);
        store.record(text_entry(&long)).expect("record");
        let shown = store.list_recent(10).expect("list")[0]
            .text
            .clone()
            .expect("preview");
        assert_eq!(
            shown.chars().count(),
            PREVIEW_CHARS + 1,
            "应为 500 字符 + 省略号"
        );
        assert!(shown.ends_with('…'));
    }

    #[test]
    fn list_recent_keeps_text_at_exact_limit() {
        let mut store = temp_store("preview-exact");
        let exact = "y".repeat(PREVIEW_CHARS);
        store.record(text_entry(&exact)).expect("record");
        let shown = store.list_recent(10).expect("list")[0]
            .text
            .clone()
            .expect("preview");
        assert_eq!(shown, exact, "恰好上限不应截断或加省略号");
    }

    #[test]
    fn get_returns_full_text_beyond_preview_limit() {
        let mut store = temp_store("full-text");
        let long = "z".repeat(PREVIEW_CHARS * 3);
        let id = match store.record(text_entry(&long)).expect("record") {
            RecordOutcome::Inserted(entry) => entry.id,
            _ => panic!("expected insert"),
        };
        let fetched = store.get(id).expect("get").expect("exists");
        assert_eq!(
            fetched.text.as_deref(),
            Some(long.as_str()),
            "回贴依赖全文,不得截断"
        );
    }

    #[test]
    fn list_recent_falls_back_to_html_text_preview() {
        let mut store = temp_store("html-preview");
        let mut entry = text_entry("ignored");
        entry.kind = kind::RICH_TEXT;
        entry.text = None;
        entry.html = Some("<p>Hello <b>world</b></p>".into());
        entry.content_hash = "hash-html-only".into();
        store.record(entry).expect("record");
        let shown = store.list_recent(10).expect("list")[0]
            .text
            .clone()
            .expect("preview");
        assert_eq!(shown, "Hello world");
        // html 全文不回传,搜索与预览由上面的 text 兜底覆盖
        assert!(store.list_recent(10).expect("list")[0].html.is_none());
    }

    #[test]
    fn list_recent_omits_rtf() {
        let mut store = temp_store("no-rtf");
        let mut entry = text_entry("rich");
        entry.kind = kind::RICH_TEXT;
        entry.rtf = Some("{\\rtf1 rich}".into());
        entry.content_hash = "hash-rich".into();
        store.record(entry).expect("record");
        let listed = store.list_recent(10).expect("list");
        assert!(listed[0].rtf.is_none(), "列表不应回传 rtf 全文");
        assert_eq!(listed[0].text.as_deref(), Some("rich"));
    }

    #[test]
    fn search_reads_beyond_preview_and_reports_original_unicode_length() {
        let mut store = temp_store("search-full");
        let text = format!("{}尾部 Needle 100%_", "文😀".repeat(400));
        store.record(text_entry(&text)).unwrap();
        let hits = store.search_recent(10, "needle 100%_").unwrap();
        assert_eq!(hits.len(), 1);
        assert!(hits[0].text.as_ref().unwrap().contains("Needle"));
        assert_eq!(hits[0].text_length, Some(text.chars().count() as i64));
        assert_eq!(store.search_recent(10, "尾部").unwrap().len(), 1);
        assert!(store.search_recent(10, "unmatched").unwrap().is_empty());
        let mut file = text_entry("file-search");
        file.kind = kind::FILES;
        file.text = None;
        file.files = Some(vec![r"C:\Work Folder\报告%_.pdf".into()]);
        store.record(file).unwrap();
        assert_eq!(
            store
                .search_recent(10, r"work folder\报告%_")
                .unwrap()
                .len(),
            1
        );
    }

    #[test]
    fn search_uses_visible_rich_text_including_legacy_html_only_entries() {
        let mut store = temp_store("rich-search");
        let data_dir = store.blobs_dir.parent().unwrap().to_path_buf();
        let mut entry = text_entry("Visible body");
        entry.kind = kind::RICH_TEXT;
        entry.html = Some("<p style=\"font-size:20px\">Visible body</p>".into());
        store.record(entry).unwrap();
        assert_eq!(store.search_recent(10, "body").unwrap().len(), 1);
        assert!(store.search_recent(10, "font-size").unwrap().is_empty());
        store
            .conn
            .execute("UPDATE clipboard_entries SET text = NULL", [])
            .unwrap();
        drop(store);
        let reopened = Store::open(&data_dir).unwrap();
        assert_eq!(
            reopened.search_recent(10, "body").unwrap()[0].text_length,
            Some(12)
        );
        assert!(reopened.search_recent(10, "font-size").unwrap().is_empty());
        assert!(reopened.get(1).unwrap().unwrap().html.is_some());
    }

    #[test]
    fn delete_cleans_image_copy_but_never_original_files() {
        let mut store = temp_store("delete");
        let original = store.blobs_dir.parent().unwrap().join("original.txt");
        fs::write(&original, "keep this file").unwrap();
        let mut image = text_entry("image");
        image.kind = kind::IMAGE;
        image.image_png = Some(vec![1, 2, 3]);
        store.record(image).unwrap();
        let saved = store.list_recent(10).unwrap().remove(0);
        assert!(Path::new(saved.blob_path.as_ref().unwrap()).exists());
        assert!(store.delete(saved.id).unwrap());
        assert!(!Path::new(saved.blob_path.as_ref().unwrap()).exists());
        assert!(!store.delete(saved.id).unwrap());

        let mut file = text_entry("file");
        file.kind = kind::FILES;
        file.files = Some(vec![original.to_string_lossy().into_owned()]);
        store.record(file).unwrap();
        let id = store.list_recent(10).unwrap()[0].id;
        // 损坏的 blob 路径也不能让删除操作越过应用图片目录。
        store
            .conn
            .execute(
                "UPDATE clipboard_entries SET blob_path = ?1 WHERE id = ?2",
                params![original.to_string_lossy(), id],
            )
            .unwrap();
        store.delete(id).unwrap();
        assert_eq!(fs::read_to_string(original).unwrap(), "keep this file");
    }

    #[test]
    fn clearing_history_preserves_favorites_and_removes_image_copies() {
        let mut store = temp_store("clear");
        store.record(text_entry("favorite")).unwrap();
        let favorite_id = store.list_recent(10).unwrap()[0].id;
        store.toggle_pin(favorite_id).unwrap();
        let mut image = text_entry("discard-image");
        image.kind = kind::IMAGE;
        image.image_png = Some(vec![1, 2, 3]);
        store.record(image).unwrap();
        store.clear_unpinned().unwrap();
        let remaining = store.list_recent(10).unwrap();
        assert_eq!(remaining.len(), 1);
        assert_eq!(remaining[0].id, favorite_id);
        assert!(fs::read_dir(&store.blobs_dir).unwrap().next().is_none());
    }
}
