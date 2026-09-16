import { getCurrentWebview } from "@tauri-apps/api/webview";
import { invoke } from "@tauri-apps/api/core";

export const ready = () => invoke<void>("plugin_ready");
export const focusSearch = () => invoke<void>("plugin_api", { domain: "panel", method: "focusSearch", args: {} });
export const focusPlugin = () => invoke<void>("plugin_api", { domain: "panel", method: "focus", args: {} });
export const onPluginLeave = (callback: () => void) => getCurrentWebview().listen("plugin://leave", callback);
export const onPluginQuery = (callback: (query: string) => void) =>
  getCurrentWebview().listen<{ query: string }>("plugin://query", event => callback(event.payload.query));
export const hidePanel = () => invoke<void>("plugin_api", { domain: "panel", method: "hide", args: {} });

/** 壳通道封装:宿主事件订阅,组件不直接触碰 invoke / listen */

/** 宿主输入变化(plugin://enter,payload.query 为当前搜索词) */
export function onPluginEnter(callback: (query: string) => void): Promise<() => void> {
  return getCurrentWebview().listen<{ query?: string }>("plugin://enter", (event) => {
    callback(event.payload.query ?? "");
  }).then((unlisten) => unlisten);
}

/** 宿主转发的导航/动作键(plugin://key) */
export function onPluginKey(
  callback: (key: string, ctrl: boolean) => void,
): Promise<() => void> {
  return getCurrentWebview().listen<{ key: string; ctrl: boolean }>("plugin://key", (event) => {
    callback(event.payload.key, event.payload.ctrl);
  }).then((unlisten) => unlisten);
}
