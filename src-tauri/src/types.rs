use serde::Serialize;

/// 剪贴板条目类型常量。数据库与前端共用这组值,前端在 src/api/clipboard.ts 保持同步。
pub mod kind {
    pub const TEXT: i64 = 1;
    pub const RICH_TEXT: i64 = 2;
    pub const IMAGE: i64 = 3;
    pub const FILES: i64 = 4;
}

/// 传给前端的条目结构,字段命名转 camelCase
#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ClipboardEntry {
    pub id: i64,
    pub kind: i64,
    pub text: Option<String>,
    pub html: Option<String>,
    pub rtf: Option<String>,
    pub blob_path: Option<String>,
    pub files: Option<Vec<String>>,
    pub pinned: bool,
    pub created_at: i64,
}

/// watcher 采集到的一次剪贴板内容
#[derive(Debug)]
pub struct NewEntry {
    pub kind: i64,
    pub text: Option<String>,
    pub html: Option<String>,
    pub rtf: Option<String>,
    pub image_png: Option<Vec<u8>>,
    pub files: Option<Vec<String>>,
    pub content_hash: String,
}
