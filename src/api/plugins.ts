import { invoke } from "@tauri-apps/api/core";

/** 宿主侧插件运行时接口(Rust: src-tauri/src/plugin/api.rs) */

export interface PluginKeywordInfo {
  command: string;
  description?: string;
}

export interface PluginInfo {
  id: string;
  name: string;
  persistent: boolean;
  keywords: PluginKeywordInfo[];
}

export function listPlugins(): Promise<PluginInfo[]> {
  return invoke<PluginInfo[]>("list_plugins");
}

/** 打开插件并把 query 通过 plugin://enter 事件送达;其他插件 webview 隐藏 */
export function openPlugin(pluginId: string, query: string): Promise<void> {
  return invoke<void>("open_plugin", { pluginId, query });
}

/** 隐藏全部插件 webview(进设置等宿主自有视图时用);恢复走 openPlugin */
export function hidePlugins(): Promise<void> {
  return invoke<void>("hide_plugins");
}

/** 把宿主输入框的导航按键转发给当前插件页面 */
export function sendPluginKey(key: string, ctrl: boolean): Promise<void> {
  return invoke<void>("send_plugin_key", { key, ctrl });
}
