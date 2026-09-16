import { invoke } from "@tauri-apps/api/core";
import { getCurrentWebview } from "@tauri-apps/api/webview";

export const formatJson = (text: string, compact: boolean) =>
  invoke<string>("plugin_api", { domain: "json", method: "format", args: { text, compact } });
export const filterJson = (text: string, expression: string) =>
  invoke<string>("plugin_api", { domain: "json", method: "filter", args: { text, expression } });
export const transformJson = (text: string, operation: "escape" | "unescape" | "typescript") =>
  invoke<string>("plugin_api", { domain: "json", method: "transform", args: { text, operation } });
export const readClipboardText = () =>
  invoke<string>("plugin_api", { domain: "clipboard", method: "readText", args: {} });
export const copyText = (text: string) =>
  invoke<void>("plugin_api", { domain: "clipboard", method: "write", args: { text } });
export const hidePanel = () =>
  invoke<void>("plugin_api", { domain: "panel", method: "hide", args: {} });
export const ready = () => invoke<void>("plugin_ready");
export const onEnter = (callback: (query: string) => void) =>
  getCurrentWebview().listen<{ query?: string }>("plugin://enter", event => callback(event.payload.query ?? ""));
export const onLeave = (callback: () => void) => getCurrentWebview().listen("plugin://leave", callback);
export const onKey = (callback: (key: string) => void) =>
  getCurrentWebview().listen<{ key: string }>("plugin://key", event => callback(event.payload.key));
