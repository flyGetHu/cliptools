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

const entries = ref<ClipboardEntry[]>([]);
const query = ref("");
const favOnly = ref(false);
const selectedIndex = ref(0);
const copiedId = ref<number | null>(null);
const loadError = ref("");
const announce = ref("");
const searchInput = ref<HTMLInputElement | null>(null);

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

function onKeydown(event: KeyboardEvent): void {
  // IME 组词态的按键(Enter 上屏、方向键选候选)不得触发面板行为
  if (event.isComposing || event.keyCode === 229) return;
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

watch(selectedIndex, async () => {
  await nextTick();
  document
    .querySelector(".item.selected")
    ?.scrollIntoView({ block: "nearest" });
});

watch(query, () => {
  selectedIndex.value = 0;
});

watch(favOnly, () => {
  selectedIndex.value = 0;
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
    <section v-else class="list" role="listbox" aria-label="剪贴板历史">
      <HistoryItem
        v-for="(entry, index) in filtered"
        :key="entry.id"
        :entry="entry"
        :selected="index === selectedIndex"
        :copied="entry.id === copiedId"
        @select="selectAndCopy(index)"
        @toggle-pin="togglePinAt(index)"
      />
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

.fav-toggle {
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

.fav-toggle:hover {
  color: #d7dae0;
}

.fav-toggle.active {
  color: #e2b93b;
  border-color: #6a5a24;
  background: #2e2a1e;
}

.fav-toggle svg {
  width: 16px;
  height: 16px;
  display: block;
}

.fav-toggle path {
  fill: none;
  stroke: currentColor;
  stroke-width: 1.6;
  stroke-linejoin: round;
}

.fav-toggle.active path {
  fill: currentColor;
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
