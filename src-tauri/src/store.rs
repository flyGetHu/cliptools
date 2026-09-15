use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use rusqlite::{params, Connection, OptionalExtension, Row};

use crate::types::{ClipboardEntry, NewEntry};

/// 历史条数上限,超出后按时间淘汰最旧的未收藏条目
pub const HISTORY_LIMIT: i64 = 500;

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
        Ok(Self { conn, blobs_dir })
    }

    pub fn record(&mut self, entry: NewEntry) -> Result<RecordOutcome, StoreError> {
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

    pub fn list_recent(&self, limit: i64) -> Result<Vec<ClipboardEntry>, StoreError> {
        let mut stmt = self.conn.prepare(
            "SELECT id, kind, text, html, rtf, blob_path, files, pinned, created_at
             FROM clipboard_entries
             ORDER BY created_at DESC, id DESC
             LIMIT ?1",
        )?;
        let rows = stmt.query_map(params![limit], map_entry)?;
        Ok(rows.collect::<Result<Vec<_>, _>>()?)
    }

    pub fn get(&self, id: i64) -> Result<Option<ClipboardEntry>, StoreError> {
        let entry = self
            .conn
            .query_row(
                "SELECT id, kind, text, html, rtf, blob_path, files, pinned, created_at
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

    /// 淘汰超出保留数量的最旧未收藏条目,同时清理其 blob 文件
    fn enforce_limit(&mut self, keep: i64) -> Result<(), StoreError> {
        let victims: Vec<(i64, Option<String>)> = {
            let mut stmt = self.conn.prepare(
                "SELECT id, blob_path FROM clipboard_entries
                 WHERE pinned = 0
                 ORDER BY created_at DESC, id DESC
                 LIMIT -1 OFFSET ?1",
            )?;
            let rows = stmt.query_map(params![keep], |row| {
                Ok((row.get::<_, i64>(0)?, row.get::<_, Option<String>>(1)?))
            })?;
            rows.collect::<Result<Vec<_>, _>>()?
        };
        for (id, blob_path) in victims {
            self.conn
                .execute("DELETE FROM clipboard_entries WHERE id = ?1", params![id])?;
            if let Some(path) = blob_path {
                // 文件删不掉只记日志,不阻断淘汰
                if let Err(err) = fs::remove_file(&path) {
                    if err.kind() != std::io::ErrorKind::NotFound {
                        log::warn!("清理 blob 文件失败 {path}: {err}");
                    }
                }
            }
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
}
