import { invoke } from "@tauri-apps/api/core";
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
  html: string | null;
  rtf: string | null;
  blobPath: string | null;
  files: string[] | null;
  pinned: boolean;
  createdAt: number;
}

export function listHistory(limit = 500): Promise<ClipboardEntry[]> {
  return invoke<ClipboardEntry[]>("list_history", { limit });
}

export function copyEntry(id: number): Promise<void> {
  return invoke<void>("copy_entry", { id });
}

export function togglePin(id: number): Promise<ClipboardEntry> {
  return invoke<ClipboardEntry>("toggle_pin", { id });
}

/** 订阅剪贴板历史变化,返回取消订阅函数 */
export function onHistoryChanged(callback: () => void): Promise<() => void> {
  return listen("clipboard://history-changed", callback).then((unlisten) => unlisten);
}
