<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from "vue";
import { getCurrentWindow } from "@tauri-apps/api/window";
import HistoryItem from "./components/HistoryItem.vue";
import {
  copyEntry,
  listHistory,
  onHistoryChanged,
  type ClipboardEntry,
} from "./api/clipboard";

const entries = ref<ClipboardEntry[]>([]);
const query = ref("");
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
  if (!keyword) return entries.value;
  return entries.value.filter((entry) => {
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
    </header>
    <p v-if="loadError" class="error" role="alert">{{ loadError }}</p>
    <p v-if="filtered.length === 0" class="empty" role="status">
      {{ query ? "没有匹配的条目" : "暂无剪贴板历史,复制点内容试试" }}
    </p>
    <section v-else class="list" role="listbox" aria-label="剪贴板历史">
      <HistoryItem
        v-for="(entry, index) in filtered"
        :key="entry.id"
        :entry="entry"
        :selected="index === selectedIndex"
        :copied="entry.id === copiedId"
        @select="selectAndCopy(index)"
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
}

.search {
  width: 100%;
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
