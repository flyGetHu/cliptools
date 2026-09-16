import { convertFileSrc, invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";

/** 条目类型,与 Rust 侧 src-tauri/src/types.rs 的 kind 常量保持同步 */
export const KIND = {
  TEXT: 1,
  RICH_TEXT: 2,
  IMAGE: 3,
  FILES: 4,
} as const;

export interface ClipboardEntry {
  id: number;
  kind: number;
  text: string | null;
  textLength: number | null;
  html: string | null;
  rtf: string | null;
  blobPath: string | null;
  files: string[] | null;
  pinned: boolean;
  createdAt: number;
}

export type Category = "all" | "text" | "image" | "file" | "star";
export interface HistoryPage { entries: ClipboardEntry[]; total: number; favoriteCount: number }
export function listHistory(query = "", category: Category = "all", offset = 0, limit = 60): Promise<HistoryPage> {
  return invoke<HistoryPage>("history_page", { limit, query, category, offset });
}

export const imageUrl = (path: string) => convertFileSrc(path);
export const historyDetail = (id: number) => invoke<ClipboardEntry>("history_detail", { id });
export const deleteEntry = (id: number) => invoke<void>("delete_entry", { id });
export const clearHistory = () => invoke<void>("clear_history");

export function copyEntry(id: number): Promise<void> {
  return invoke<void>("copy_entry", { id });
}

/** 粘贴回原应用:写剪贴板 → 隐藏面板 → 等焦点 → 模拟 Ctrl+V(壳完成全部时序) */
export function pasteEntry(id: number): Promise<void> {
  return invoke<void>("paste_entry", { id });
}

export function togglePin(id: number): Promise<ClipboardEntry> {
  return invoke<ClipboardEntry>("toggle_pin", { id });
}

/** 订阅剪贴板历史变化,返回取消订阅函数 */
export function onHistoryChanged(callback: () => void): Promise<() => void> {
  return listen("clipboard://history-changed", callback).then((unlisten) => unlisten);
}
