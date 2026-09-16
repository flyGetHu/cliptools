<script setup lang="ts">
import { nextTick, onMounted, onUnmounted, ref } from "vue";
import { beginHotkeyRecord, cancelHotkeyRecord, commitHotkeyRecord, getHotkeys, onRecordedHotkey, type HotkeyInfo } from "../api/settings";

const emit = defineEmits<{ exit: [] }>();
const hotkeys = ref<HotkeyInfo[]>([]);
const recordingId = ref("");
const hint = ref("");
const error = ref("");
const busy = ref(false);
const loading = ref(true);
const saved = ref("");
const backButton = ref<HTMLButtonElement | null>(null);
const isMac = navigator.platform.toLowerCase().includes("mac");

function describeError(err: unknown): string {
  const message = err instanceof Error ? err.message : String(err);
  return message.includes("HotKey already registered")
    ? "这个快捷键已被其他应用占用，请点击组合键重新设置。"
    : message;
}
function formatHotkey(shortcut: string): string {
  const names: Record<string, string> = { ctrl: "Ctrl", alt: "Alt", shift: "Shift", super: isMac ? "Cmd" : "Win", space: "Space" };
  return shortcut.split("+").map(p => names[p.toLowerCase()] ?? p.toUpperCase()).join(" + ");
}
async function load(): Promise<void> {
  loading.value = true;
  try { hotkeys.value = await getHotkeys(); }
  catch (err) { error.value = describeError(err); }
  finally { loading.value = false; }
}
async function startRecord(id: string): Promise<void> {
  if (busy.value || recordingId.value) return;
  busy.value = true;
  try {
    await beginHotkeyRecord(id);
    recordingId.value = id;
    error.value = "";
    hint.value = "";
    saved.value = "";
  } catch (err) { error.value = describeError(err); }
  finally { busy.value = false; }
}
async function cancel(): Promise<void> {
  const wasRecording = recordingId.value;
  recordingId.value = "";
  hint.value = "";
  if (wasRecording) {
    try { await cancelHotkeyRecord(); await load(); }
    catch (err) { error.value = describeError(err); }
  }
}
async function requestExit(): Promise<void> {
  if (busy.value) return;
  await cancel();
  emit("exit");
}
async function onKeydown(event: KeyboardEvent): Promise<void> {
  if (!recordingId.value) {
    if (event.key === "Escape") { event.preventDefault(); await requestExit(); }
    return;
  }
  event.preventDefault();
  event.stopPropagation();
  if (busy.value || event.repeat) return;
  if (event.key === "Escape") { await cancel(); return; }
  if (event.isComposing || event.keyCode === 229) return;
  const parts = [event.ctrlKey ? "ctrl" : "", event.altKey ? "alt" : "", event.shiftKey ? "shift" : "", event.metaKey ? "super" : ""].filter(Boolean);
  if (["Control", "Alt", "Shift", "Meta"].includes(event.key)) {
    hint.value = parts.length ? formatHotkey(parts.join("+")) + " + …" : "";
    return;
  }
  const key = /^Key[A-Z]$/.test(event.code) ? event.code.slice(3).toLowerCase()
    : /^Digit\d$/.test(event.code) ? event.code.slice(5)
    : event.code === "Space" ? "space" : /^F([1-9]|1[0-2])$/.test(event.code) ? event.code.toLowerCase()
    : /^[a-z0-9]$/i.test(event.key) ? event.key.toLowerCase() : event.key === " " ? "space" : "";
  if (!key || (!event.ctrlKey && !event.altKey && !event.metaKey)) {
    error.value = "请使用 Ctrl、Alt 或系统键，搭配字母、数字、空格或 F1–F12。";
    return;
  }
  await applyShortcut(recordingId.value, [...parts, key].join("+"));
}
async function applyShortcut(pluginId: string, shortcut: string): Promise<void> {
  if (busy.value || recordingId.value !== pluginId) return;
  busy.value = true;
  try {
    await commitHotkeyRecord(pluginId, shortcut);
    error.value = "";
    saved.value = "快捷键已更新";
  } catch (err) { error.value = describeError(err); }
  finally {
    recordingId.value = "";
    hint.value = "";
    busy.value = false;
    await load();
  }
}
function onBlur(): void { if (!busy.value) void cancel(); }
let offRecorded: (() => void) | undefined;
let disposed = false;
onMounted(async () => {
  window.addEventListener("blur", onBlur);
  await nextTick();
  backButton.value?.focus();
  await load();
  try {
    const off = await onRecordedHotkey(value => { void applyShortcut(value.pluginId, value.shortcut); });
    if (disposed) off(); else offRecorded = off;
  } catch (err) { error.value = describeError(err); }
});
onUnmounted(() => {
  disposed = true;
  offRecorded?.();
  window.removeEventListener("blur", onBlur);
  void cancelHotkeyRecord();
});
defineExpose({ onKeydown });
</script>

<template>
  <section class="settings" aria-label="功能快捷键设置">
    <header>
      <button ref="backButton" class="back" aria-label="返回功能" title="返回功能 · Esc" :disabled="busy" @click="requestExit">
        <svg viewBox="0 0 24 24" aria-hidden="true"><path d="m15 18-6-6 6-6" /></svg>
      </button>
      <h1>功能快捷键</h1>
      <kbd class="exit-hint">Esc 返回</kbd>
    </header>
    <div class="settings-body" :aria-busy="loading">
    <p class="intro">每个功能都可以直接唤起。再次按下当前功能的快捷键，隐藏面板。</p>
    <div class="column-labels" aria-hidden="true"><span>内置功能</span><span>全局快捷键</span></div>
    <p v-if="loading && !hotkeys.length" class="loading" role="status">正在读取快捷键…</p>
    <div v-for="item in hotkeys" :key="item.pluginId" class="setting">
      <div class="row">
        <span class="feature-name">{{ item.name }}</span>
        <button class="hotkey" :class="{ recording: recordingId === item.pluginId }"
          :disabled="busy || (!!recordingId && recordingId !== item.pluginId)"
          :aria-label="'修改' + item.name + '快捷键'" :aria-pressed="recordingId === item.pluginId" @click="startRecord(item.pluginId)">
          <span v-if="recordingId === item.pluginId" role="status">{{ hint || "按下新快捷键…" }}</span>
          <template v-else v-for="(key, index) in formatHotkey(item.shortcut).split(' + ')" :key="index"><span v-if="index" class="key-plus" aria-hidden="true">+</span><kbd>{{ key }}</kbd></template>
        </button>
      </div>
      <p v-if="item.error" class="error" role="alert">{{ describeError(item.error) }}</p>
    </div>
    <p v-if="error" class="error" role="alert">{{ error }}</p>
    <button v-if="!loading && !hotkeys.length && error" class="cancel" @click="error = ''; load()">重新读取</button>
    <div v-if="recordingId" class="recording-help" role="status">
      <span>Esc 取消；离开窗口会恢复原快捷键。</span>
      <button class="cancel" :disabled="busy" @click="cancel">取消录制</button>
    </div>
    <p v-else class="tip">点击组合键开始录制。键位冲突时保留原设置；也可从功能列表或托盘打开。</p>
    <p v-if="saved" class="saved-message" role="status">{{ saved }}</p>
    <p class="builtin-note">所有功能均为应用内置，随应用一起更新。</p>
    </div>
  </section>
</template>

<style scoped>
.settings { display: flex; flex-direction: column; flex: 1; min-height: 0; }
header { display: flex; align-items: center; gap: 10px; height: 64px; flex: none; padding: 0 16px; border-bottom: 1px solid var(--ui-line); }
h1 { font-size: 16px; margin: 0; font-weight: 600; }
.back { display: grid; place-items: center; width: 32px; height: 32px; color: var(--ui-muted); border: none; background: transparent; }
.back:hover { background: var(--ui-hover); }
.exit-hint { margin-left: auto; font-size: 12px; color: var(--ui-muted); }
.settings-body { width: 100%; max-width: 660px; margin: 0 auto; padding: 24px; overflow: auto; }
svg { width: 20px; height: 20px; fill: none; stroke: currentColor; stroke-width: 1.7; }
.intro, .tip, .builtin-note { color: var(--ui-muted); font-size: 12px; line-height: 1.7; }
.intro { margin: 0 0 24px; }
.column-labels { display: flex; justify-content: space-between; padding: 0 16px 10px; border-bottom: 1px solid var(--ui-line); font-size: 12px; color: var(--ui-muted); }
.setting { padding: 14px 16px; border-bottom: 1px solid var(--ui-line); background: var(--ui-surface); }
.feature-name { font-weight: 500; }
.row { display: flex; justify-content: space-between; align-items: center; gap: 10px; }
.hotkey { min-width: 162px; min-height: 38px; display: inline-flex; align-items: center; justify-content: center; gap: 6px; padding: 5px 8px; color: var(--ui-text); background: var(--ui-surface-subtle); border: 1px solid var(--ui-control-line); font-size: 12px; }
.hotkey:hover { border-color: var(--ui-accent); background: var(--ui-accent-soft); }
.hotkey.recording { color: var(--ui-accent); background: var(--ui-accent-soft); border-color: var(--ui-accent); }
.hotkey kbd { min-width: 24px; padding: 3px 4px; line-height: 1.3; }
.key-plus { color: var(--ui-muted); font-size: 11px; }
.loading { padding: 20px 16px; font-size: 13px; color: var(--ui-muted); }
.saved-message { color: var(--ui-success); font-size: 12px; }
.error { margin: 10px 0 0; color: var(--ui-danger); font-size: 12px; line-height: 1.6; overflow-wrap: anywhere; }
.recording-help { margin-top: 14px; padding: 12px 14px; color: var(--ui-accent); background: var(--ui-accent-soft); border-radius: var(--ui-radius); font-size: 12px; line-height: 1.7; }
.cancel { margin-top: 10px; padding: 6px 10px; display: block; color: var(--ui-text); border: 1px solid var(--ui-control-line); border-radius: 4px; background: var(--ui-surface); }
.builtin-note { margin: 28px 0 0; padding-top: 16px; border-top: 1px solid var(--ui-line); }
</style>
