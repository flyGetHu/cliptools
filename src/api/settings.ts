import { invoke } from "@tauri-apps/api/core";

export function getHotkey(): Promise<string> {
  return invoke<string>("get_hotkey");
}

/** 进入录制:后端临时注销当前快捷键,录制中按原键不会隐藏面板 */
export function beginHotkeyRecord(): Promise<void> {
  return invoke<void>("begin_hotkey_record");
}

/** 提交新快捷键;失败时后端已回滚原键,错误信息随 reject 返回 */
export function commitHotkeyRecord(shortcut: string): Promise<string> {
  return invoke<string>("commit_hotkey_record", { shortcut });
}

/** 取消录制:后端恢复注册原快捷键 */
export function cancelHotkeyRecord(): Promise<void> {
  return invoke<void>("cancel_hotkey_record");
}
