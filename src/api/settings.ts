import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
export interface HotkeyInfo { pluginId: string; name: string; shortcut: string; error: string | null }
export const getHotkeys = () => invoke<HotkeyInfo[]>("get_hotkeys");
export const beginHotkeyRecord = (pluginId: string) => invoke<void>("begin_hotkey_record", { pluginId });
export const commitHotkeyRecord = (pluginId: string, shortcut: string) =>
  invoke<void>("commit_hotkey_record", { pluginId, shortcut });
export const cancelHotkeyRecord = () => invoke<void>("cancel_hotkey_record");

export const onRecordedHotkey = (callback: (value: { pluginId: string; shortcut: string }) => void) =>
  listen<{ pluginId: string; shortcut: string }>("hotkey://recorded", event => callback(event.payload));
