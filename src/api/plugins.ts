import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
export const onFocusSearch = (callback: () => void) => listen("plugin://focus-search", callback);

export interface PluginInfo {
  id: string;
  name: string;
  iconText: string | null;
  description: string;
  searchPlaceholder: string | null;
}
export interface Activation { pluginId: string; query: string; revision: number }
export const listPlugins = () => invoke<PluginInfo[]>("list_plugins");
export const initializePlugins = () => invoke<Activation>("initialize_plugins");
export const openPlugin = (pluginId: string, query = "") =>
  invoke<Activation | null>("open_plugin", { pluginId, query });
export const queryPlugin = (pluginId: string, query: string) =>
  invoke<void>("query_plugin", { pluginId, query });
export const hidePlugins = () => invoke<void>("hide_plugins");
export const hidePanel = () => invoke<void>("hide_panel");
export const startPanelDrag = () => invoke<void>("start_panel_drag");
export const sendPluginKey = (pluginId: string, key: string, ctrl: boolean) =>
  invoke<void>("send_plugin_key", { pluginId, key, ctrl });
export const onPluginActivated = (callback: (active: Activation) => void) =>
  listen<Activation>("plugin://activated", event => callback(event.payload));
export const onRuntimeError = (callback: (error: string) => void) =>
  listen<string>("plugin://error", event => callback(event.payload));
