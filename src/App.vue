<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from "vue";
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

let unlisten: (() => void) | null = null;
let copiedTimer: ReturnType<typeof setTimeout> | undefined;

const filtered = computed(() => {
  const keyword = query.value.trim().toLowerCase();
  if (!keyword) return entries.value;
  return entries.value.filter((entry) => {
    const haystacks = [entry.text ?? "", entry.html ?? "", ...(entry.files ?? [])];
    return haystacks.some((text) => text.toLowerCase().includes(keyword));
  });
});

async function refresh(): Promise<void> {
  try {
    entries.value = await listHistory();
    if (selectedIndex.value >= filtered.value.length) {
      selectedIndex.value = 0;
    }
  } catch (err) {
    loadError.value = String(err);
  }
}

async function copySelected(): Promise<void> {
  const entry = filtered.value[selectedIndex.value];
  if (!entry) return;
  try {
    await copyEntry(entry.id);
    copiedId.value = entry.id;
    clearTimeout(copiedTimer);
    copiedTimer = setTimeout(() => {
      copiedId.value = null;
    }, 1200);
  } catch (err) {
    loadError.value = String(err);
  }
}

function selectAndCopy(index: number): void {
  selectedIndex.value = index;
  void copySelected();
}

function onKeydown(event: KeyboardEvent): void {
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
});

onUnmounted(() => {
  unlisten?.();
  window.removeEventListener("keydown", onKeydown);
  clearTimeout(copiedTimer);
});
</script>

<template>
  <main class="app">
    <header class="toolbar">
      <input
        v-model="query"
        class="search"
        type="text"
        placeholder="搜索剪贴板历史…"
        autofocus
      />
      <span class="hint">↑↓ 选择 · Enter 复制</span>
    </header>
    <p v-if="loadError" class="error">{{ loadError }}</p>
    <section class="list">
      <p v-if="filtered.length === 0" class="empty">
        {{ query ? "没有匹配的条目" : "暂无剪贴板历史,复制点内容试试" }}
      </p>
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
</style>

<style scoped>
.app {
  height: 100vh;
  display: flex;
  flex-direction: column;
  padding: 10px;
}

.toolbar {
  display: flex;
  flex-direction: column;
  gap: 4px;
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

.hint {
  font-size: 11px;
  color: #8b919c;
  text-align: center;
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
  font-size: 13px;
}
</style>
