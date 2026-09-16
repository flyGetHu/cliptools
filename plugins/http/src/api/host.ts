import { invoke } from "@tauri-apps/api/core";
import { getCurrentWebview } from "@tauri-apps/api/webview";
import type { HttpRequest, HttpResponse, Workspace } from "../model";

const call = <T>(domain: string, method: string, args: unknown = {}) => invoke<T>("plugin_api", { domain, method, args });
export const sendRequest = (id: string, request: HttpRequest) => call<HttpResponse>("http", "send", { id, request });
export const cancelRequest = (id: string) => call<void>("http", "cancel", { id });
export const readClipboard = () => call<string>("clipboard", "readText");
export const copyText = (text: string) => call<void>("clipboard", "write", { text });
export const formatJson = (text: string) => call<string>("json", "format", { text, compact: false });
export const loadWorkspace = () => call<Workspace | null>("storage", "get", { key: "workspace-v1" });
export const saveWorkspace = (value: Workspace) => call<void>("storage", "set", { key: "workspace-v1", value });
export const hidePanel = () => call<void>("panel", "hide");
export const focusPanel = () => call<void>("panel", "focus");
export const ready = () => invoke<void>("plugin_ready");
export const onEnter = (callback: () => void) => getCurrentWebview().listen("plugin://enter", callback);
export const onLeave = (callback: () => void) => getCurrentWebview().listen("plugin://leave", callback);
export const onKey = (callback: (key: string, ctrl: boolean) => void) =>
  getCurrentWebview().listen<{ key: string; ctrl: boolean }>("plugin://key", event => callback(event.payload.key, event.payload.ctrl));
