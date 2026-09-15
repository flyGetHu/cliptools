<script setup lang="ts">
import { ref } from "vue";
import {
  beginHotkeyRecord,
  cancelHotkeyRecord,
  commitHotkeyRecord,
  getHotkey,
} from "../api/settings";

/** 设置视图:快捷键录制;Esc 返回。录制逻辑与一期一致 */
const emit = defineEmits<{ exit: [] }>();

const hotkey = ref("");
const recording = ref(false);
const hotkeyError = ref("");
/** 录制中已按下的修饰键提示,如 "Ctrl + Alt + …" */
const recordingHint = ref("");

function describeError(err: unknown): string {
  if (typeof err === "string") return err;
  if (err instanceof Error) return err.message;
  return String(err);
}

/** "alt+space" → "Alt + Space" */
function formatHotkey(shortcut: string): string {
  const labels: Record<string, string> = {
    ctrl: "Ctrl",
    alt: "Alt",
    shift: "Shift",
    super: "Win",
    space: "Space",
  };
  return shortcut
    .split("+")
    .map((part) => labels[part] ?? part.toUpperCase())
    .join(" + ");
}

/** 物理按键 code → 快捷键 token;不支持的键返回 null */
function codeToShortcutKey(code: string): string | null {
  if (/^Key[A-Z]$/.test(code)) return code.slice(3).toLowerCase();
  if (/^Digit\d$/.test(code)) return code.slice(5);
  if (code === "Space") return "space";
  if (/^F([1-9]|1[0-2])$/.test(code)) return code.toLowerCase();
  return null;
}

async function startRecord(): Promise<void> {
  if (recording.value) return;
  try {
    await beginHotkeyRecord();
    recording.value = true;
    hotkeyError.value = "";
    recordingHint.value = "";
  } catch (err) {
    hotkeyError.value = `进入录制失败:${describeError(err)}`;
  }
}

/** cancel=true 走后端恢复原键;false 表示已提交成功,仅退出录制态 */
async function stopRecording(cancel: boolean): Promise<void> {
  recording.value = false;
  recordingHint.value = "";
  if (cancel) {
    try {
      await cancelHotkeyRecord();
    } catch (err) {
      hotkeyError.value = `恢复原快捷键失败:${describeError(err)}`;
    }
  }
}

/** 对外:进入设置时预加载当前快捷键;返回宿主前收尾录制态 */
async function load(): Promise<void> {
  recording.value = false;
  hotkeyError.value = "";
  try {
    hotkey.value = await getHotkey();
  } catch (err) {
    hotkeyError.value = `读取快捷键失败:${describeError(err)}`;
  }
}

async function requestExit(): Promise<void> {
  if (recording.value) {
    await stopRecording(true);
  }
  emit("exit");
}

/** 录制态拦截一切按键;非录制态仅响应 Esc 返回 */
async function onKeydown(event: KeyboardEvent): Promise<void> {
  if (!recording.value) {
    if (event.key === "Escape") {
      event.preventDefault();
      await requestExit();
    }
    return;
  }
  event.preventDefault();
  event.stopPropagation();
  if (event.key === "Escape") {
    await stopRecording(true);
    return;
  }
  const modifiers = [
    event.ctrlKey ? "Ctrl" : "",
    event.altKey ? "Alt" : "",
    event.shiftKey ? "Shift" : "",
    event.metaKey ? "Win" : "",
  ].filter(Boolean);
  if (["Control", "Alt", "Shift", "Meta"].includes(event.key)) {
    recordingHint.value = modifiers.length > 0 ? `${modifiers.join(" + ")} + …` : "";
    return;
  }
  const key = codeToShortcutKey(event.code);
  if (!key) {
    hotkeyError.value = `不支持的按键 ${event.key},仅支持字母 / 数字 / 空格 / F1-F12`;
    return;
  }
  if (!event.ctrlKey && !event.altKey && !event.metaKey) {
    hotkeyError.value = "快捷键需包含 Ctrl、Alt 或 Win 修饰键";
    return;
  }
  const shortcut = [
    event.ctrlKey ? "ctrl" : "",
    event.altKey ? "alt" : "",
    event.shiftKey ? "shift" : "",
    event.metaKey ? "super" : "",
    key,
  ]
    .filter(Boolean)
    .join("+");
  await applyShortcut(shortcut);
}

async function applyShortcut(shortcut: string): Promise<void> {
  try {
    const applied = await commitHotkeyRecord(shortcut);
    hotkey.value = applied;
    await stopRecording(false);
    hotkeyError.value = "";
  } catch (err) {
    // 后端已回滚原键;退出录制态,错误就地展示
    await stopRecording(false);
    hotkeyError.value = describeError(err);
  }
}

defineExpose({ load, onKeydown });
</script>

<template>
  <section class="settings" aria-label="设置">
    <header class="settings-header">
      <button class="back-btn" title="返回" aria-label="返回" @click="requestExit">
        <svg viewBox="0 0 24 24" aria-hidden="true">
          <path d="M15 18l-6-6 6-6" />
        </svg>
      </button>
      <h2>设置</h2>
    </header>
    <div class="settings-row">
      <div class="settings-label">
        <span class="settings-name">唤起快捷键</span>
        <span class="settings-desc">全局唤起 / 隐藏面板</span>
      </div>
      <button class="hotkey-btn" :class="{ recording }" @click="startRecord">
        {{ recording ? recordingHint || "按下新快捷键…" : formatHotkey(hotkey) }}
      </button>
    </div>
    <p v-if="hotkeyError" class="error" role="alert">{{ hotkeyError }}</p>
    <p class="settings-tip">
      {{
        recording
          ? "松开按键立即生效,Esc 取消;冲突时保留原快捷键"
          : "支持 Ctrl / Alt / Win 与字母、数字、空格、F1-F12 组合"
      }}
    </p>
  </section>
</template>

<style scoped>
.settings {
  flex: 1;
  display: flex;
  flex-direction: column;
  padding-top: 4px;
}

.settings-header {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 14px;
}

.settings-header h2 {
  margin: 0;
  font-size: 15px;
  font-weight: 600;
}

.back-btn {
  display: inline-flex;
  padding: 4px;
  border: none;
  background: none;
  color: #8b919c;
  cursor: pointer;
}

.back-btn:hover {
  color: #d7dae0;
}

.back-btn svg {
  width: 16px;
  height: 16px;
  display: block;
}

.back-btn path {
  fill: none;
  stroke: currentColor;
  stroke-width: 2;
  stroke-linecap: round;
  stroke-linejoin: round;
}

.settings-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 12px 10px;
  border: 1px solid #2b2f38;
  border-radius: 10px;
  background: #22252d;
}

.settings-name {
  display: block;
  font-size: 14px;
  color: #d7dae0;
}

.settings-desc {
  display: block;
  margin-top: 2px;
  font-size: 12px;
  color: #8b919c;
}

.hotkey-btn {
  min-width: 130px;
  padding: 8px 14px;
  font-size: 13px;
  font-family: inherit;
  color: #d7dae0;
  background: #262a33;
  border: 1px solid #333842;
  border-radius: 8px;
  cursor: pointer;
}

.hotkey-btn:hover {
  border-color: #3d6ea5;
}

.hotkey-btn.recording {
  color: #7fb7e8;
  border-color: #3d6ea5;
  background: #22303f;
}

.settings-tip {
  margin: 10px 2px 0;
  font-size: 12px;
  color: #8b919c;
}

.error {
  margin: 8px 0 0;
  padding: 6px 10px;
  font-size: 12px;
  color: #d48a8a;
  background: #35262a;
  border-radius: 6px;
}
</style>
