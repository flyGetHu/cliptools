<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from "vue";
import { getCurrentWindow } from "@tauri-apps/api/window";
import HistoryItem from "./components/HistoryItem.vue";
import {
  copyEntry,
  listHistory,
  onHistoryChanged,
  togglePin,
  type ClipboardEntry,
} from "./api/clipboard";
import {
  beginHotkeyRecord,
  cancelHotkeyRecord,
  commitHotkeyRecord,
  getHotkey,
} from "./api/settings";

const entries = ref<ClipboardEntry[]>([]);
const query = ref("");
const favOnly = ref(false);
const selectedIndex = ref(0);
const copiedId = ref<number | null>(null);
const loadError = ref("");
const announce = ref("");
const searchInput = ref<HTMLInputElement | null>(null);

type View = "list" | "settings";
const view = ref<View>("list");
const hotkey = ref("");
const recording = ref(false);
const hotkeyError = ref("");
/** 录制中已按下的修饰键提示,如 "Ctrl + Alt + …" */
const recordingHint = ref("");

let unlisten: (() => void) | null = null;
let copiedTimer: ReturnType<typeof setTimeout> | undefined;
let hideTimer: ReturnType<typeof setTimeout> | undefined;

const filtered = computed(() => {
  const keyword = query.value.trim().toLowerCase();
  return entries.value.filter((entry) => {
    if (favOnly.value && !entry.pinned) return false;
    if (!keyword) return true;
    const haystacks = [entry.text ?? "", entry.html ?? "", ...(entry.files ?? [])];
    return haystacks.some((text) => text.toLowerCase().includes(keyword));
  });
});

/** 初始渲染窗口与扩容批量;视口约 10 条,60 条含 5 屏以上缓冲 */
const RENDER_WINDOW = 60;
const RENDER_BATCH = 60;
/** 实际挂载的条目数:一次性挂载全部 500 条的 DOM 是内存大头,按需扩容 */
const visibleCount = ref(RENDER_WINDOW);
const rendered = computed(() => filtered.value.slice(0, visibleCount.value));

/** 滚动接近底部时批量扩展渲染窗口 */
function onListScroll(event: Event): void {
  const el = event.target as HTMLElement;
  if (el.scrollTop + el.clientHeight < el.scrollHeight - 400) return;
  if (visibleCount.value < filtered.value.length) {
    visibleCount.value += RENDER_BATCH;
  }
}

function describeError(err: unknown): string {
  if (typeof err === "string") return err;
  if (err instanceof Error) return err.message;
  return String(err);
}

async function refresh(): Promise<void> {
  try {
    entries.value = await listHistory();
    loadError.value = "";
    if (selectedIndex.value >= filtered.value.length) {
      selectedIndex.value = 0;
    }
  } catch (err) {
    loadError.value = `加载历史失败:${describeError(err)}`;
  }
}

async function hidePanel(): Promise<void> {
  try {
    await getCurrentWindow().hide();
  } catch (err) {
    loadError.value = `隐藏窗口失败:${describeError(err)}`;
  }
}

async function copySelected(): Promise<void> {
  const entry = filtered.value[selectedIndex.value];
  if (!entry) return;
  try {
    await copyEntry(entry.id);
    copiedId.value = entry.id;
    announce.value = "已复制到剪贴板";
    clearTimeout(copiedTimer);
    copiedTimer = setTimeout(() => {
      copiedId.value = null;
    }, 1200);
    clearTimeout(hideTimer);
    // 留出反馈可见的时间,再按品类惯例收起面板
    hideTimer = setTimeout(() => {
      void hidePanel();
    }, 400);
  } catch (err) {
    loadError.value = `复制失败:${describeError(err)}`;
    announce.value = "复制失败";
  }
}

function selectAndCopy(index: number): void {
  selectedIndex.value = index;
  void copySelected();
}

async function togglePinAt(index: number): Promise<void> {
  const entry = filtered.value[index];
  if (!entry) return;
  try {
    const updated = await togglePin(entry.id);
    const i = entries.value.findIndex((e) => e.id === updated.id);
    if (i >= 0) entries.value[i] = updated;
    announce.value = updated.pinned ? "已收藏" : "已取消收藏";
  } catch (err) {
    loadError.value = `切换收藏失败:${describeError(err)}`;
  }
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

async function enterSettings(): Promise<void> {
  view.value = "settings";
  hotkeyError.value = "";
  recording.value = false;
  try {
    hotkey.value = await getHotkey();
  } catch (err) {
    hotkeyError.value = `读取快捷键失败:${describeError(err)}`;
  }
}

async function exitSettings(): Promise<void> {
  if (recording.value) {
    await stopRecording(true);
  }
  view.value = "list";
  hotkeyError.value = "";
  void nextTick(() => searchInput.value?.focus());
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

function onSettingsKeydown(event: KeyboardEvent): void {
  if (!recording.value) {
    if (event.key === "Escape") {
      event.preventDefault();
      void exitSettings();
    }
    return;
  }
  // 录制态:拦截一切按键,防止误触面板既有行为
  event.preventDefault();
  event.stopPropagation();
  if (event.key === "Escape") {
    void stopRecording(true);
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
  void applyShortcut(shortcut);
}

async function applyShortcut(shortcut: string): Promise<void> {
  try {
    const applied = await commitHotkeyRecord(shortcut);
    hotkey.value = applied;
    await stopRecording(false);
    hotkeyError.value = "";
    announce.value = `快捷键已更新为 ${formatHotkey(applied)}`;
  } catch (err) {
    // 后端已回滚原键;退出录制态,错误就地展示
    await stopRecording(false);
    hotkeyError.value = describeError(err);
  }
}

function onKeydown(event: KeyboardEvent): void {
  // IME 组词态的按键(Enter 上屏、方向键选候选)不得触发面板行为
  if (event.isComposing || event.keyCode === 229) return;
  if (view.value === "settings") {
    onSettingsKeydown(event);
    return;
  }
  if (event.key === "Escape") {
    event.preventDefault();
    void hidePanel();
    return;
  }
  if (filtered.value.length === 0) {
    return;
  }
  if (event.ctrlKey && event.key.toLowerCase() === "p") {
    // 阻止 webview 打印对话框
    event.preventDefault();
    void togglePinAt(selectedIndex.value);
    return;
  }
  if (event.key === "ArrowDown") {
    selectedIndex.value = Math.min(selectedIndex.value + 1, filtered.value.length - 1);
    event.preventDefault();
  } else if (event.key === "ArrowUp") {
    selectedIndex.value = Math.max(selectedIndex.value - 1, 0);
    event.preventDefault();
  } else if (event.key === "Enter") {
    void copySelected();
  }
}

async function onWindowFocus(): Promise<void> {
  query.value = "";
  selectedIndex.value = 0;
  copiedId.value = null;
  await refresh();
  void nextTick(() => searchInput.value?.focus());
}

watch(selectedIndex, async (index) => {
  // 键盘导航越过当前窗口时先扩容,保证目标条目已挂载再滚动
  if (index >= visibleCount.value) {
    visibleCount.value = index + RENDER_BATCH;
  }
  await nextTick();
  document
    .querySelector(".item.selected")
    ?.scrollIntoView({ block: "nearest" });
});

watch(query, () => {
  selectedIndex.value = 0;
  visibleCount.value = RENDER_WINDOW;
});

watch(favOnly, () => {
  selectedIndex.value = 0;
  visibleCount.value = RENDER_WINDOW;
});

onMounted(async () => {
  await refresh();
  unlisten = await onHistoryChanged(() => {
    void refresh();
  });
  window.addEventListener("keydown", onKeydown);
  window.addEventListener("focus", onWindowFocus);
  void nextTick(() => searchInput.value?.focus());
});

onUnmounted(() => {
  unlisten?.();
  window.removeEventListener("keydown", onKeydown);
  window.removeEventListener("focus", onWindowFocus);
  clearTimeout(copiedTimer);
  clearTimeout(hideTimer);
});
</script>

<template>
  <main class="app">
    <span class="sr-only" role="status" aria-live="polite">{{ announce }}</span>
    <template v-if="view === 'list'">
      <header class="toolbar">
        <input
          ref="searchInput"
          v-model="query"
          class="search"
          type="text"
          placeholder="搜索剪贴板历史 · ↑↓ 选择 · Enter 复制"
          aria-label="搜索剪贴板历史"
          spellcheck="false"
          autocomplete="off"
        />
        <button
          class="fav-toggle"
          :class="{ active: favOnly }"
          :aria-pressed="favOnly"
          :title="favOnly ? '显示全部条目' : '仅看收藏'"
          :aria-label="favOnly ? '显示全部条目' : '仅看收藏'"
          @click="favOnly = !favOnly"
        >
          <svg viewBox="0 0 24 24" aria-hidden="true">
            <path
              d="M12 2.5l2.9 6 6.6.9-4.8 4.6 1.2 6.5L12 17.4l-5.9 3.1 1.2-6.5L2.5 9.4l6.6-.9z"
            />
          </svg>
        </button>
        <button
          class="gear-btn"
          title="设置"
          aria-label="设置"
          @click="enterSettings"
        >
          <svg viewBox="0 0 24 24" aria-hidden="true">
            <path d="M4 21v-7M4 10V3M12 21v-9M12 8V3M20 21v-5M20 12V3M1 14h6M9 8h6M17 16h6" />
          </svg>
        </button>
      </header>
      <p v-if="loadError" class="error" role="alert">{{ loadError }}</p>
      <p v-if="filtered.length === 0" class="empty" role="status">
        {{
          favOnly
            ? "没有收藏的条目,点条目上的星标或按 Ctrl+P 收藏"
            : query
              ? "没有匹配的条目"
              : "暂无剪贴板历史,复制点内容试试"
        }}
      </p>
      <section
        v-else
        class="list"
        role="listbox"
        aria-label="剪贴板历史"
        @scroll.passive="onListScroll"
      >
        <HistoryItem
          v-for="(entry, index) in rendered"
          :key="entry.id"
          :entry="entry"
          :selected="index === selectedIndex"
          :copied="entry.id === copiedId"
          @select="selectAndCopy(index)"
          @toggle-pin="togglePinAt(index)"
        />
      </section>
    </template>
    <section v-else class="settings" aria-label="设置">
      <header class="settings-header">
        <button class="back-btn" title="返回" aria-label="返回列表" @click="exitSettings">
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
  </main>
</template>

<style>
:root {
  font-family: "Segoe UI", "Microsoft YaHei", Inter, system-ui, sans-serif;
  font-size: 14px;
  color: #d7dae0;
  background-color: #1e2127;
  -webkit-font-smoothing: antialiased;
}

* {
  box-sizing: border-box;
}

body {
  margin: 0;
}

.sr-only {
  position: absolute;
  width: 1px;
  height: 1px;
  margin: -1px;
  padding: 0;
  overflow: hidden;
  clip: rect(0 0 0 0);
  white-space: nowrap;
  border: 0;
}
</style>

<style scoped>
.app {
  height: 100vh;
  display: flex;
  flex-direction: column;
  padding: 10px;
}

.toolbar {
  margin-bottom: 8px;
  display: flex;
  gap: 6px;
}

.search {
  flex: 1;
  padding: 9px 12px;
  font-size: 14px;
  color: #d7dae0;
  background: #262a33;
  border: 1px solid #333842;
  border-radius: 8px;
  outline: none;
}

.search:focus {
  border-color: #3d6ea5;
}

.fav-toggle,
.gear-btn {
  flex: none;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 38px;
  border: 1px solid #333842;
  border-radius: 8px;
  background: #262a33;
  color: #8b919c;
  cursor: pointer;
}

.fav-toggle:hover,
.gear-btn:hover {
  color: #d7dae0;
}

.fav-toggle.active {
  color: #e2b93b;
  border-color: #6a5a24;
  background: #2e2a1e;
}

.fav-toggle svg,
.gear-btn svg {
  width: 16px;
  height: 16px;
  display: block;
}

.fav-toggle path,
.gear-btn path {
  fill: none;
  stroke: currentColor;
  stroke-width: 1.6;
  stroke-linecap: round;
  stroke-linejoin: round;
}

.fav-toggle.active path {
  fill: currentColor;
}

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
  margin: 0 0 8px;
  padding: 6px 10px;
  font-size: 12px;
  color: #d48a8a;
  background: #35262a;
  border-radius: 6px;
}

.list {
  flex: 1;
  overflow-y: auto;
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.empty {
  margin-top: 40px;
  text-align: center;
  color: #8b919c;
  font-size: 14px;
}
</style>
