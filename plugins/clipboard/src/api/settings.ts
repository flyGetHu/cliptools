import { invoke } from "@tauri-apps/api/core";

export type PasteGesture = "singleClick" | "doubleClick";
export const getPasteGesture = () => invoke<PasteGesture>("get_clipboard_paste_gesture");
export const setPasteGesture = (gesture: PasteGesture) =>
  invoke<void>("set_clipboard_paste_gesture", { gesture });
