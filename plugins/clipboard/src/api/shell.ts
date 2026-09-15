import { listen } from "@tauri-apps/api/event";

/** 壳通道封装:宿主事件订阅,组件不直接触碰 invoke / listen */

/** 宿主输入变化(plugin://enter,payload.query 为当前搜索词) */
export function onPluginEnter(callback: (query: string) => void): Promise<() => void> {
  return listen<{ query?: string }>("plugin://enter", (event) => {
    callback(event.payload.query ?? "");
  }).then((unlisten) => unlisten);
}

/** 宿主转发的导航/动作键(plugin://key) */
export function onPluginKey(
  callback: (key: string, ctrl: boolean) => void,
): Promise<() => void> {
  return listen<{ key: string; ctrl: boolean }>("plugin://key", (event) => {
    callback(event.payload.key, event.payload.ctrl);
  }).then((unlisten) => unlisten);
}
