<script setup lang="ts">
import { computed, onMounted, onUnmounted, ref, watch } from "vue";
import HistoryItem from "./components/HistoryItem.vue";
import {
  copyEntry,
  listHistory,
  onHistoryChanged,
  pasteEntry,
  togglePin,
  type ClipboardEntry,
} from "./api/clipboard";
import { onPluginEnter, onPluginKey } from "./api/shell";

/**
 * 第一方剪贴板插件:列表/搜索过滤/收藏/复制/粘贴回原应用。
 * 交互:单击 = 复制(面板保留);双击、↑↓+Enter = 粘贴回原应用(壳完成时序)。
 * 搜索框在壳宿主(超级输入框),本页通过 plugin://enter 事件接收 query,
 * 键盘导航通过 plugin://key 事件接收宿主转发。
 */

const entries = ref<ClipboardEntry[]>([]);
const query = ref("");
const favOnly = ref(false);
const selectedIndex = ref(0);
const copiedId = ref<number | null>(null);
const loadError = ref("");
const announce = ref("");

function describeError(err: unknown): string {
  if (typeof err === "string") return err;
  if (err instanceof Error) return err.message;
  return String(err);
}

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

/** 单击:仅复制并留在面板(双击/Enter 才粘贴,给连击留出窗口) */
async function copySelected(): Promise<void> {
  const entry = filtered.value[selectedIndex.value];
  if (!entry) return;
  try {
    await copyEntry(entry.id);
    copiedId.value = entry.id;
    announce.value = "已复制到剪贴板";
    copiedTimer = setTimeout(() => {
      copiedId.value = null;
    }, 1200);
  } catch (err) {
    loadError.value = `复制失败:${describeError(err)}`;
    announce.value = "复制失败";
  }
}

/** 双击 / Enter:粘贴回原应用(写剪贴板 → 隐藏面板 → 等焦点 → Ctrl+V,壳完成) */
async function pasteSelected(): Promise<void> {
  const entry = filtered.value[selectedIndex.value];
  if (!entry) return;
  try {
    await pasteEntry(entry.id);
    announce.value = "已粘贴到原应用";
  } catch (err) {
    loadError.value = `粘贴失败:${describeError(err)}`;
    announce.value = "粘贴失败";
  }
}

function selectAndCopy(index: number): void {
  selectedIndex.value = index;
  void copySelected();
}

function selectAndPaste(index: number): void {
  selectedIndex.value = index;
  void pasteSelected();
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

/** 宿主转发的按键:↑↓ 导航、Enter 粘贴、Ctrl+P 收藏 */
function onHostKey(payload: { key: string; ctrl: boolean }): void {
  if (payload.key === "ArrowDown") {
    selectedIndex.value = Math.min(selectedIndex.value + 1, filtered.value.length - 1);
  } else if (payload.key === "ArrowUp") {
    selectedIndex.value = Math.max(selectedIndex.value - 1, 0);
  } else if (payload.key === "Enter") {
    void pasteSelected();
  } else if (payload.ctrl && payload.key.toLowerCase() === "p") {
    void togglePinAt(selectedIndex.value);
  } else if (payload.key === "Home") {
    selectedIndex.value = 0;
  } else if (payload.key === "End") {
    selectedIndex.value = Math.max(filtered.value.length - 1, 0);
  }
}

watch(selectedIndex, async (index) => {
  // 键盘导航越过当前窗口时先扩容,保证目标条目已挂载再滚动
  if (index >= visibleCount.value) {
    visibleCount.value = index + RENDER_BATCH;
  }
  await new Promise((resolve) => requestAnimationFrame(resolve));
  document.querySelector(".item.selected")?.scrollIntoView({ block: "nearest" });
});

watch(query, () => {
  selectedIndex.value = 0;
  visibleCount.value = RENDER_WINDOW;
});

watch(favOnly, () => {
  selectedIndex.value = 0;
  visibleCount.value = RENDER_WINDOW;
});

let unlisteners: Array<() => void> = [];
let copiedTimer: ReturnType<typeof setTimeout> | undefined;

onMounted(async () => {
  await refresh();
  unlisteners.push(
    await onHistoryChanged(() => {
      void refresh();
    }),
  );
  unlisteners.push(
    await onPluginEnter((queryText) => {
      query.value = queryText;
    }),
  );
  unlisteners.push(
    await onPluginKey((key, ctrl) => {
      onHostKey({ key, ctrl });
    }),
  );
});

onUnmounted(() => {
  unlisteners.forEach((unlisten) => unlisten());
  unlisteners = [];
  clearTimeout(copiedTimer);
});
</script>

<template>
  <main class="clipboard">
    <span class="sr-only" role="status" aria-live="polite">{{ announce }}</span>
    <div class="filter-bar">
      <button
        class="filter-btn"
        :class="{ active: !favOnly }"
        :aria-pressed="!favOnly"
        @click="favOnly = false"
      >
        全部
      </button>
      <button
        class="filter-btn"
        :class="{ active: favOnly }"
        :aria-pressed="favOnly"
        @click="favOnly = true"
      >
        收藏
      </button>
    </div>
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
        @paste="selectAndPaste(index)"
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
.clipboard {
  height: 100vh;
  display: flex;
  flex-direction: column;
  padding: 6px 10px 10px;
}

.filter-bar {
  display: flex;
  gap: 6px;
  margin-bottom: 6px;
}

.filter-btn {
  padding: 4px 12px;
  font-size: 12px;
  font-family: inherit;
  color: #8b919c;
  background: #262a33;
  border: 1px solid #333842;
  border-radius: 8px;
  cursor: pointer;
}

.filter-btn:hover {
  color: #d7dae0;
}

.filter-btn.active {
  color: #d7dae0;
  border-color: #3d6ea5;
  background: #22303f;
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
