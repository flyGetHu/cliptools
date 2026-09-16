<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from "vue";
import HistoryItem from "./components/HistoryItem.vue";
import PasteSettings from "./components/PasteSettings.vue";
import type { PasteGesture } from "./api/settings";
import ToolIcon from "./components/ToolIcon.vue";
import {
  KIND, copyEntry, listHistory, onHistoryChanged, pasteEntry, togglePin,
  historyDetail, deleteEntry, clearHistory, imageUrl, type ClipboardEntry, type Category,
} from "./api/clipboard";
import { onPluginEnter, onPluginKey, ready, hidePanel, focusSearch, focusPlugin, onPluginLeave, onPluginQuery } from "./api/shell";

const categories: { id: Category; label: string }[] = [
  { id: "all", label: "全部" }, { id: "text", label: "文本" },
  { id: "image", label: "图像" }, { id: "file", label: "文件" }, { id: "star", label: "收藏" },
];
const entries = ref<ClipboardEntry[]>([]);
const query = ref("");
const category = ref<Category>("all");
const selectedId = ref<number | null>(null);
const copiedId = ref<number | null>(null);
const error = ref("");
const notice = ref("");
const loading = ref(true);
const busy = ref(false);
const pasteGesture = ref<PasteGesture | null>(null);
const showPreferences = ref(false);
const preferencesButton = ref<HTMLButtonElement | null>(null);
const now = ref(Date.now());
const total = ref(0);
const favoriteCount = ref(0);
const loadingMore = ref(false);
let active = false;
const list = ref<HTMLElement | null>(null);
const menu = ref<{ x: number; y: number } | null>(null);
const confirmDialog = ref<HTMLDialogElement | null>(null);
const confirmTarget = ref<ClipboardEntry | "clear" | null>(null);
const showDetail = ref(false);
const detailLoading = ref(false);
const detail = ref<ClipboardEntry | null>(null);
const detailBack = ref<HTMLButtonElement | null>(null);
let request = 0;
let detailRequest = 0;
let disposed = false;
let noticeTimer: ReturnType<typeof setTimeout> | undefined;
let searchTimer: ReturnType<typeof setTimeout> | undefined;
let clockTimer: ReturnType<typeof setInterval> | undefined;
const unlisteners: Array<() => void> = [];
const primaryModifier = navigator.platform.toLowerCase().includes("mac") ? "⌘" : "Ctrl";
const selectedIndex = computed(() => entries.value.findIndex(entry => entry.id === selectedId.value));
const selected = computed(() => showDetail.value ? detail.value : entries.value[selectedIndex.value]);
const emptyText = computed(() => query.value.trim() ? "没有找到匹配内容，试试其他关键词。"
  : category.value === "star" ? "还没有收藏。选中常用内容后，点击右侧星标即可收藏。"
  : category.value === "image" ? "复制一张图片，它会出现在这里。"
  : category.value === "file" ? "在文件管理器中复制文件，即可记录文件路径。"
  : "复制一些文字、图片或文件，历史记录会自动出现在这里。");
function fail(err: unknown): void { error.value = err instanceof Error ? err.message : String(err); }
function notify(text: string): void {
  notice.value = text;
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => { notice.value = ""; copiedId.value = null; }, 2400);
}
async function refresh(): Promise<void> {
  if (!active) return;
  const revision = ++request;
  loading.value = true;
  loadingMore.value = false;
  const wanted = Math.max(60, entries.value.length);
  const rows: ClipboardEntry[] = [];
  try {
    do {
      const page = await listHistory(query.value, category.value, rows.length, Math.min(1000, wanted - rows.length));
      if (disposed || revision !== request || !active) return;
      rows.push(...page.entries);
      total.value = page.total;
      favoriteCount.value = page.favoriteCount;
      if (!page.entries.length || rows.length >= page.total) break;
    } while (rows.length < wanted);
    entries.value = rows;
    error.value = "";
  } catch (err) { if (revision === request) fail(err); }
  finally { if (revision === request) loading.value = false; }
}
async function loadMore(): Promise<boolean> {
  if (!active || loading.value || loadingMore.value || entries.value.length >= total.value) return false;
  const revision = request;
  loadingMore.value = true;
  try {
    const page = await listHistory(query.value, category.value, entries.value.length);
    if (revision !== request || !active) return false;
    entries.value.push(...page.entries);
    total.value = page.total;
    favoriteCount.value = page.favoriteCount;
    return page.entries.length > 0;
  } catch (err) { if (revision === request) fail(err); return false; }
  finally { if (revision === request) loadingMore.value = false; }
}
async function moveSelection(key: string): Promise<void> {
  const revision = request;
  if (key === "End") { while (await loadMore()) { /* Reach the actual last record, including old favorites. */ } }
  else if (key === "ArrowDown" && selectedIndex.value === entries.value.length - 1) await loadMore();
  if (revision !== request || !active) return;
  const index = key === "Home" ? 0 : key === "End" ? entries.value.length - 1
    : selectedIndex.value + (key === "ArrowDown" ? 1 : -1);
  selectedId.value = entries.value[Math.max(0, Math.min(index, entries.value.length - 1))]?.id ?? null;
}
watch(entries, rows => {
  if (!rows.some(entry => entry.id === selectedId.value)) selectedId.value = rows[0]?.id ?? null;
});
watch([query, category], () => {
  request++;
  entries.value = [];
  total.value = 0;
  loading.value = true;
  loadingMore.value = false;
  menu.value = null;
  if (list.value) list.value.scrollTop = 0;
  clearTimeout(searchTimer);
  if (active) searchTimer = setTimeout(() => { void refresh(); }, 90);
});
watch(selectedIndex, async () => {
  await nextTick();
  document.getElementById("entry-" + selectedId.value)?.scrollIntoView({ block: "nearest" });
});
function onListScroll(event: Event): void {
  const el = event.target as HTMLElement;
  if (el.scrollTop + el.clientHeight >= el.scrollHeight - 400) void loadMore();
}
function selectEntry(id: number): void { selectedId.value = id; list.value?.focus({ preventScroll: true }); }
async function action(kind: "copy" | "paste" | "pin"): Promise<void> {
  const entry = selected.value;
  if (!active || !entry || busy.value) return;
  menu.value = null;
  busy.value = true;
  error.value = "";
  try {
    if (kind === "copy") {
      await copyEntry(entry.id);
      copiedId.value = entry.id;
      notify("已复制到剪贴板");
    } else if (kind === "paste") {
      await pasteEntry(entry.id);
    } else {
      const updated = await togglePin(entry.id);
      // Keep the bounded list preview; toggle_pin returns the full stored entry.
      const item = entries.value.find(item => item.id === entry.id);
      if (item) item.pinned = updated.pinned;
      if (detail.value?.id === entry.id) detail.value.pinned = updated.pinned;
      notify(updated.pinned ? "已收藏" : "已取消收藏");
      await refresh();
    }
  } catch (err) { fail(err); }
  finally { busy.value = false; }
}
async function openDetail(): Promise<void> {
  const entry = selected.value;
  if (!entry) return;
  const revision = ++detailRequest;
  menu.value = null;
  showDetail.value = true;
  detailLoading.value = true;
  detail.value = entry;
  await nextTick();
  detailBack.value?.focus();
  try {
    const full = await historyDetail(entry.id);
    if (revision === detailRequest && showDetail.value) detail.value = full;
  } catch (err) { fail(err); }
  finally { if (revision === detailRequest) detailLoading.value = false; }
}
function closeDetail(): void {
  detailRequest++;
  showDetail.value = false;
  detail.value = null;
  void nextTick(() => list.value?.focus());
}
async function askDelete(clear = false): Promise<void> {
  const entry = selected.value;
  if (!clear && !entry) return;
  menu.value = null;
  confirmTarget.value = clear ? "clear" : entry!;
  try {
    await focusPlugin();
    if (!active) return;
    confirmDialog.value?.showModal();
    confirmDialog.value?.querySelector<HTMLButtonElement>("[autofocus]")?.focus();
  } catch (err) { confirmTarget.value = null; fail(err); }
}
function closeConfirm(): void { confirmDialog.value?.close(); confirmTarget.value = null; void nextTick(() => list.value?.focus()); }
async function confirmDelete(): Promise<void> {
  const target = confirmTarget.value;
  if (!target || busy.value) return;
  busy.value = true;
  try {
    if (target === "clear") await clearHistory();
    else await deleteEntry(target.id);
    closeConfirm();
    if (showDetail.value) closeDetail();
    await refresh();
    notify(target === "clear" ? "已清空未收藏的历史" : "已删除这条历史");
    list.value?.focus();
  } catch (err) { closeConfirm(); fail(err); }
  finally { busy.value = false; }
}
function showMenu(event: MouseEvent, id: number): void {
  selectedId.value = id;
  menu.value = { x: Math.max(8, Math.min(event.clientX, window.innerWidth - 200)), y: Math.max(8, Math.min(event.clientY, window.innerHeight - 232)) };
  void nextTick(() => document.querySelector<HTMLButtonElement>(".context-menu button")?.focus());
}
function changeCategory(direction: number): void {
  const index = categories.findIndex(item => item.id === category.value);
  category.value = categories[(index + direction + categories.length) % categories.length]!.id;
}
function handleKey(key: string, ctrl = false): boolean {
  if (confirmDialog.value?.open) { if (key === "Escape") closeConfirm(); return true; }
  if (showPreferences.value && !showDetail.value) {
    if (key !== "Escape") return false;
    showPreferences.value = false;
    preferencesButton.value?.focus();
    return true;
  }
  if (key === "Escape") {
    if (menu.value) { menu.value = null; list.value?.focus(); }
    else if (showDetail.value) closeDetail();
    else void hidePanel();
  } else if (ctrl && key.toLowerCase() === "c") void action("copy");
  else if (ctrl && key.toLowerCase() === "p") void action("pin");
  else if (key === "Enter") void action("paste");
  else if (key === "Delete") askDelete();
  else if (key === " " && !showDetail.value) void openDetail();
  else if (key === "/" || (ctrl && key.toLowerCase() === "f")) void focusSearch().catch(fail);
  else if (!showDetail.value && ["ArrowUp", "ArrowDown", "Home", "End"].includes(key)) {
    void moveSelection(key);
  } else if (!showDetail.value && key === "ArrowLeft") changeCategory(-1);
  else if (!showDetail.value && key === "ArrowRight") changeCategory(1);
  else return false;
  return true;
}
function onWindowKey(event: KeyboardEvent): void {
  if (event.isComposing || event.keyCode === 229 || confirmDialog.value?.open) return;
  if (event.key !== "Escape" && event.target instanceof Element && event.target.closest(".paste-settings")) return;
  if ((event.key === "ContextMenu" || (event.shiftKey && event.key === "F10")) && selected.value && !showDetail.value) {
    event.preventDefault();
    const rect = document.getElementById("entry-" + selectedId.value)?.getBoundingClientRect();
    if (rect) showMenu(new MouseEvent("contextmenu", { clientX: rect.left + 24, clientY: rect.top + 24 }), selected.value.id);
    return;
  }
  if (menu.value && ["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) {
    event.preventDefault();
    const buttons = [...document.querySelectorAll<HTMLButtonElement>(".context-menu button")];
    const index = buttons.findIndex(button => button === document.activeElement);
    const next = event.key === "Home" ? 0 : event.key === "End" ? buttons.length - 1
      : (index + (event.key === "ArrowDown" ? 1 : -1) + buttons.length) % buttons.length;
    buttons[next]?.focus();
    return;
  }
  if (event.target instanceof HTMLButtonElement && ["Enter", " "].includes(event.key)) return;
  if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "c" && window.getSelection()?.toString()) return;
  if (handleKey(event.key, event.ctrlKey || event.metaKey)) {
    event.preventDefault();
    if (["ArrowLeft", "ArrowRight"].includes(event.key) && event.target instanceof Element && event.target.closest(".filter-button")) {
      void nextTick(() => document.querySelector<HTMLButtonElement>(".filter-button.active")?.focus());
    }
  }
}
function onPointerDown(event: PointerEvent): void {
  if (!(event.target instanceof Element) || !event.target.closest(".context-menu")) menu.value = null;
}
onMounted(async () => {
  window.addEventListener("keydown", onWindowKey);
  window.addEventListener("pointerdown", onPointerDown);

  try {
    for (const off of [
      await onHistoryChanged(() => { if (active) void refresh(); }),
      await onPluginLeave(() => {
        active = false; request++; detailRequest++;
        clearInterval(clockTimer); clearTimeout(searchTimer); clearTimeout(noticeTimer);
        clockTimer = undefined; notice.value = ""; copiedId.value = null;
        menu.value = null; confirmDialog.value?.close(); confirmTarget.value = null;
        showDetail.value = false; detail.value = null;
        showPreferences.value = false;
      }),
      await onPluginQuery(text => { query.value = text; if (showDetail.value) closeDetail(); }),
      await onPluginEnter(text => {
        active = true; now.value = Date.now();
        clearInterval(clockTimer);
        clockTimer = setInterval(() => { now.value = Date.now(); }, 30_000);
        const unchanged = query.value === text;
        query.value = text;
        if (unchanged) void refresh();
        menu.value = null;
        if (showDetail.value) closeDetail();
      }),
      await onPluginKey((key, ctrl) => { handleKey(key, ctrl); }),
    ]) {
      if (disposed) off(); else unlisteners.push(off);
    }
    if (disposed) return;
    await ready();
  } catch (err) { fail(err); loading.value = false; }
});
onUnmounted(() => {
  disposed = true;
  request++;
  detailRequest++;
  window.removeEventListener("keydown", onWindowKey);
  window.removeEventListener("pointerdown", onPointerDown);
  unlisteners.forEach(off => off());
  clearTimeout(noticeTimer);
  clearTimeout(searchTimer);
  clearInterval(clockTimer);
});
</script>

<template>
  <main class="clipboard">
    <nav v-if="!showDetail" class="filter-bar" aria-label="历史类型">
      <button v-for="tab in categories" :key="tab.id" class="filter-button" :class="{ active: category === tab.id }"
        :aria-pressed="category === tab.id" @click="category = tab.id">
        <ToolIcon :name="tab.id" /><span>{{ tab.label }}</span>
        <span v-if="tab.id === 'star' && favoriteCount" class="count">{{ favoriteCount }}</span>
      </button>
      <button ref="preferencesButton" class="preferences-button" title="剪贴板设置" aria-label="剪贴板设置"
        :aria-expanded="showPreferences" aria-controls="paste-settings" @click="showPreferences = !showPreferences"><ToolIcon name="settings" /></button>
    </nav>
    <header v-else class="detail-header">
      <button ref="detailBack" class="back-button" @click="closeDetail"><ToolIcon name="back" /> 返回列表</button>
      <span>内容详情</span>
    </header>
    <PasteSettings v-show="showPreferences && !showDetail" v-model="pasteGesture" @load-error="showPreferences = true" />
    <div v-if="error" class="error" role="alert"><span>{{ error }}</span><button aria-label="关闭错误提示" @click="error = ''"><ToolIcon name="close" /></button></div>
    <div v-show="!showPreferences || showDetail" class="workspace">
      <section v-if="showDetail" class="detail" aria-label="完整内容" :aria-busy="detailLoading">
        <p v-if="detailLoading" class="detail-loading" role="status">正在读取完整内容…</p>
        <template v-else-if="detail">
          <img v-if="detail.kind === KIND.IMAGE && detail.blobPath" class="detail-image" :src="imageUrl(detail.blobPath)" alt="剪贴板图片" />
          <pre v-else>{{ detail.kind === KIND.FILES ? detail.files?.join('\n') : detail.text || '此条目没有可显示的文本，仍可复制或粘贴原始格式。' }}</pre>
          <p class="detail-meta">{{ new Date(detail.createdAt).toLocaleString() }}<span v-if="detail.textLength != null"> · {{ detail.textLength.toLocaleString() }} 字符</span></p>
        </template>
      </section>
      <section v-else ref="list" class="list" role="listbox" aria-label="剪贴板历史" tabindex="0"
        :aria-activedescendant="selectedId ? 'entry-' + selectedId : undefined" :aria-busy="loading" @scroll.passive="onListScroll">
        <div v-if="!entries.length" class="empty" role="status">
          <ToolIcon :name="category" />
          <strong>{{ loading ? "正在读取历史…" : error ? "暂时无法读取历史" : query.trim() ? "没有匹配的记录" : category === "star" ? "收藏常用内容" : "这里会记住你复制的内容" }}</strong>
          <p v-if="!loading && !error">{{ emptyText }}</p>
          <button v-if="error && !loading" class="retry-button" @click="refresh">重新读取</button>
        </div>
        <HistoryItem v-for="(entry, index) in entries" :key="entry.id" :entry="entry" :index="index" :now="now"
          :query="query" :selected="entry.id === selectedId" :copied="entry.id === copiedId" :paste-gesture="pasteGesture"
          @select="selectEntry(entry.id)" @paste="selectEntry(entry.id); action('paste')" @menu="showMenu($event, entry.id)" />
        <button v-if="entries.length < total" class="load-more" :disabled="loading || loadingMore" @click="loadMore">{{ loadingMore ? "正在加载…" : "加载更多" }}</button>
      </section>
      <aside class="action-rail" aria-label="条目操作">
        <button class="round primary" :disabled="!selected || busy" title="粘贴到原应用 · Enter" aria-label="粘贴到原应用" @click="action('paste')"><ToolIcon name="paste" /></button>
        <button class="round" :disabled="!selected || busy" title="复制 · Ctrl / ⌘ C" aria-label="复制内容" @click="action('copy')"><ToolIcon name="copy" /></button>
        <button class="round" :class="{ saved: selected?.pinned }" :aria-pressed="!!selected?.pinned" :disabled="!selected || busy"
          :title="selected?.pinned ? '取消收藏 · Ctrl / ⌘ P' : '收藏 · Ctrl / ⌘ P'" :aria-label="selected?.pinned ? '取消收藏' : '收藏内容'" @click="action('pin')"><ToolIcon name="star" /></button>
        <div class="rail-spacer" />
        <button class="rail-button" :disabled="!selected || showDetail" title="查看完整内容 · Space" aria-label="查看完整内容" @click="openDetail"><ToolIcon name="expand" /></button>
        <button class="rail-button" :disabled="!selected || busy" title="删除这条历史 · Delete" aria-label="删除这条历史" @click="askDelete()"><ToolIcon name="trash" /></button>
        <button class="rail-button" :disabled="busy" title="清空未收藏的历史" aria-label="清空未收藏的历史" @click="askDelete(true)"><ToolIcon name="broom" /></button>
      </aside>
    </div>
    <footer class="status-bar">
      <span role="status" aria-live="polite">{{ showPreferences && !showDetail ? "剪贴板设置" : notice || (loading ? "正在搜索…" : showDetail ? "完整内容 · 保留原始格式复制" : total + " 条记录") }}</span>
      <span v-if="showPreferences && !showDetail" class="keyboard-hints"><span><kbd>Esc</kbd> 返回列表</span></span>
      <span v-else class="keyboard-hints"><span><kbd>↑↓</kbd> 选择</span><span><kbd>Enter</kbd> 粘贴</span><span><kbd>/</kbd> 搜索</span></span>
    </footer>
    <div v-if="menu" class="context-menu" role="menu" aria-label="条目操作" :style="{ left: menu.x + 'px', top: menu.y + 'px' }">
      <button role="menuitem" @click="action('paste')"><ToolIcon name="paste" />粘贴到原应用<kbd>Enter</kbd></button>
      <button role="menuitem" @click="action('copy')"><ToolIcon name="copy" />复制内容<kbd>{{ primaryModifier }} C</kbd></button>
      <button role="menuitem" @click="action('pin')"><ToolIcon name="star" />{{ selected?.pinned ? '取消收藏' : '收藏' }}<kbd>{{ primaryModifier }} P</kbd></button>
      <button role="menuitem" @click="openDetail"><ToolIcon name="expand" />查看完整内容<kbd>Space</kbd></button>
      <button role="menuitem" class="delete-menu" @click="askDelete()"><ToolIcon name="trash" />删除历史<kbd>Delete</kbd></button>
    </div>
    <dialog ref="confirmDialog" class="confirm-dialog" aria-labelledby="confirm-title" aria-describedby="confirm-description" @cancel="closeConfirm">
      <h2 id="confirm-title">{{ confirmTarget === 'clear' ? '清空未收藏的历史？' : '删除这条历史？' }}</h2>
      <p id="confirm-description">{{ confirmTarget === 'clear' ? '所有未收藏的记录和图片副本将被删除，收藏会保留。' : confirmTarget?.pinned ? '这条记录已收藏。删除后，记录和图片副本将无法恢复。' : '删除后，这条记录和图片副本将无法恢复。' }} 原文件不受影响。</p>
      <div class="dialog-actions"><button :disabled="busy" autofocus @click="closeConfirm">取消</button><button class="danger" :disabled="busy" @click="confirmDelete">{{ busy ? '正在删除…' : '确认删除' }}</button></div>
    </dialog>
  </main>
</template>

<style scoped>
.clipboard { height: 100vh; display: flex; flex-direction: column; background: var(--ui-canvas); }
.filter-bar { display: flex; flex: none; height: 52px; gap: 8px; padding: 4px 12px 0 10px; }
.preferences-button { display: grid; place-items: center; align-self: center; flex: none; width: 40px; height: 36px; border: 0; border-radius: 5px; color: var(--ui-muted); background: transparent; }
.preferences-button:hover, .preferences-button[aria-expanded="true"] { color: var(--ui-accent); background: var(--ui-accent-soft); }
.filter-button { display: flex; flex: 1; align-items: center; justify-content: center; gap: 8px; padding: 0 8px; color: var(--ui-muted); background: transparent; border: 0; border-radius: 7px 7px 0 0; white-space: nowrap; font-size: 14px; }
.filter-button:hover { color: var(--ui-text); background: var(--ui-hover); }
.filter-button.active { background: var(--ui-surface); color: var(--ui-text); font-weight: 600; }
.filter-button.active svg { color: var(--ui-accent); }
.count { font-size: 12px; font-weight: 400; }
.workspace { display: flex; flex: 1; min-height: 0; }
.load-more { display: block; width: 100%; padding: 14px; color: var(--ui-accent); background: var(--ui-surface-subtle); border: 0; }
.list { background: var(--ui-surface); flex: 1; min-width: 0; overflow: auto; margin-left: 8px; border: 1px solid var(--ui-line); border-bottom: 0; border-radius: var(--ui-radius) 0 0 0; }
.action-rail { width: 64px; padding: 14px 8px 8px; flex: none; display: flex; flex-direction: column; align-items: center; gap: 14px; }
.round { width: 44px; height: 44px; display: grid; place-items: center; border: 1px solid var(--ui-line); border-radius: 50%; background: var(--ui-surface); color: var(--ui-muted); }
.round:not(:disabled):hover { border-color: var(--ui-accent); color: var(--ui-accent); background: var(--ui-accent-soft); }
.round.primary { background: var(--ui-accent); color: var(--ui-on-accent); border-color: transparent; }
.round.primary:focus-visible, .dialog-actions .danger:focus-visible { outline-color: var(--ui-on-accent); outline-offset: -4px; }
.round.primary:not(:disabled):hover { background: var(--ui-accent-hover); color: var(--ui-surface); }
.round.saved { color: var(--ui-accent); border-color: var(--ui-control-line); background: var(--ui-accent-soft); }
.round.saved svg { fill: currentColor; }
.rail-spacer { flex: 1; min-height: 12px; }
.rail-button { width: 40px; height: 34px; border: 0; border-radius: 5px; color: var(--ui-muted); background: transparent; display: grid; place-items: center; }
.rail-button:not(:disabled):hover { background: var(--ui-hover); color: var(--ui-text); }
.status-bar { height: 32px; flex: none; display: flex; justify-content: space-between; align-items: center; gap: 12px; padding: 0 16px; border-top: 1px solid var(--ui-line); color: var(--ui-muted); font-size: 12px; }
.status-bar > span:first-child { min-width: 0; overflow: hidden; white-space: nowrap; text-overflow: ellipsis; }
.keyboard-hints { display: flex; gap: 14px; white-space: nowrap; }
.keyboard-hints kbd { font-size: 11px; padding: 1px 4px; border: 1px solid var(--ui-line); border-radius: 3px; background: var(--ui-surface); }
.error { margin: 0; padding: 8px 14px; background: var(--ui-danger-soft); color: var(--ui-danger); display: flex; align-items: center; gap: 10px; font-size: 12px; }
.error > span { flex: 1; overflow-wrap: anywhere; }
.error > button { background: none; color: inherit; border: 0; display: grid; place-items: center; }
.empty { height: 100%; min-height: 200px; display: flex; flex-direction: column; align-items: center; justify-content: center; padding: 32px; text-align: center; }
.empty > svg { width: 32px; height: 32px; color: var(--ui-muted); margin-bottom: 18px; }
.empty strong { font-size: 16px; font-weight: 500; }
.empty p { font-size: 13px; line-height: 1.8; max-width: 310px; color: var(--ui-muted); }
.retry-button { margin-top: 16px; padding: 8px 16px; border: 1px solid var(--ui-control-line); background: var(--ui-surface); color: var(--ui-accent); }
.detail-header { height: 52px; display: flex; align-items: center; padding: 0 16px; gap: 20px; flex: none; color: var(--ui-muted); }
.back-button { display: flex; align-items: center; gap: 8px; border: 0; background: transparent; color: var(--ui-accent); padding: 8px 0; }
.detail { flex: 1; min-width: 0; overflow: auto; background: var(--ui-surface); padding: 20px 24px; user-select: text; }
.detail pre { margin: 0; white-space: pre-wrap; overflow-wrap: anywhere; font-family: inherit; font-size: 16px; line-height: 1.8; }
.detail-image { display: block; max-width: 100%; height: auto; }
.detail-meta, .detail-loading { color: var(--ui-muted); font-size: 12px; }
.detail-meta { border-top: 1px solid var(--ui-line); margin-top: 24px; padding-top: 12px; }
.context-menu { position: fixed; z-index: 20; width: 192px; padding: 5px; background: var(--ui-surface); border-radius: 8px; box-shadow: var(--ui-shadow-menu); }
.context-menu button { width: 100%; height: 40px; display: flex; align-items: center; gap: 9px; border: 0; background: transparent; color: var(--ui-text); border-radius: 4px; padding: 0 8px; font-size: 13px; }
.context-menu button:hover, .context-menu button:focus-visible { background: var(--ui-accent-soft); }
.context-menu svg { width: 16px; height: 16px; }
.context-menu kbd { margin-left: auto; font: 10px "Segoe UI", sans-serif; color: var(--ui-muted); }
.context-menu .delete-menu { color: var(--ui-danger); }
.confirm-dialog { padding: 24px; border: 0; border-radius: 12px; width: min(400px, calc(100vw - 48px)); color: var(--ui-text); box-shadow: var(--ui-shadow-dialog); }
.confirm-dialog::backdrop { background: var(--ui-scrim); }
.confirm-dialog h2 { margin: 0; font-size: 18px; font-weight: 600; }
.confirm-dialog p { margin: 14px 0 24px; color: var(--ui-muted); font-size: 13px; line-height: 1.8; }
.dialog-actions { display: flex; justify-content: flex-end; gap: 10px; }
.dialog-actions button { padding: 8px 16px; border: 1px solid var(--ui-control-line); border-radius: 5px; background: var(--ui-surface); color: var(--ui-text); }
.dialog-actions .danger { background: var(--ui-danger); color: var(--ui-surface); border-color: transparent; }
@media (max-width: 600px) { .filter-bar { gap: 2px; padding-right: 8px; } .filter-button { gap: 6px; font-size: 14px; padding: 0 6px; } .filter-button svg { width: 17px; height: 17px; } .action-rail { width: 56px; } .status-bar { padding: 0 12px; } }
</style>
