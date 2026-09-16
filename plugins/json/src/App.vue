<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from "vue";
import JsonEditor from "@cliptools/code-editor";
import EditorIcon from "./components/EditorIcon.vue";
import { formatJson, filterJson, transformJson, copyText, readClipboardText, hidePanel, ready, onEnter, onLeave, onKey } from "./api/host";

const text = ref("");
const editor = ref<InstanceType<typeof JsonEditor> | null>(null);
const filterInput = ref<HTMLInputElement | null>(null);
const expression = ref("");
const original = ref<string | null>(null);
const error = ref("");
const message = ref("");
const busy = ref(false);
const filtering = ref(false);
const wrap = ref(false);
const menu = ref<"quote" | "more" | null>(null);
const typeOutput = ref<string | null>(null);
const typeBack = ref<HTMLButtonElement | null>(null);
const hasText = computed(() => !!text.value.trim());
const unlisteners: Array<() => void> = [];
let disposed = false;
let initialized = false;
let revision = 0;
let filterRevision = 0;
let debounce: ReturnType<typeof setTimeout> | undefined;
let messageTimer: ReturnType<typeof setTimeout> | undefined;
let menuTrigger: HTMLButtonElement | null = null;
async function toggleMenu(value: "quote" | "more", event: MouseEvent): Promise<void> {
  if (menu.value === value) { menu.value = null; return; }
  menuTrigger = event.currentTarget as HTMLButtonElement;
  menu.value = value;
  await nextTick();
  document.querySelector<HTMLButtonElement>(".popup button:not(:disabled)")?.focus();
}
function closeMenu(): void { menu.value = null; menuTrigger?.focus(); }
function menuKeydown(event: KeyboardEvent): void {
  if (event.key === "Escape") { event.preventDefault(); event.stopPropagation(); closeMenu(); return; }
  if (!["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) return;
  event.preventDefault();
  const buttons = [...document.querySelectorAll<HTMLButtonElement>(".popup button:not(:disabled)")];
  const current = buttons.indexOf(document.activeElement as HTMLButtonElement);
  const index = event.key === "Home" ? 0 : event.key === "End" ? buttons.length - 1
    : (current + (event.key === "ArrowDown" ? 1 : -1) + buttons.length) % buttons.length;
  buttons[index]?.focus();
}
function menuFocusout(event: FocusEvent): void {
  if (!(event.relatedTarget instanceof Node) || !(event.currentTarget as Element).contains(event.relatedTarget)) menu.value = null;
}
function describeError(err: unknown): string { return err instanceof Error ? err.message : String(err); }
function notify(value: string): void {
  error.value = "";
  message.value = value;
  clearTimeout(messageTimer);
  messageTimer = setTimeout(() => { message.value = ""; }, 2500);
}
function changed(): void {
  revision++;
  error.value = "";
  message.value = "";
  if (expression.value.trim() && original.value === null) scheduleFilter();
}
function setText(value: string): void {
  text.value = value;
  revision++;
}
async function format(compact = false, quiet = false): Promise<void> {
  if (busy.value || !hasText.value) return;
  const before = text.value;
  const current = revision;
  busy.value = true;
  menu.value = null;
  try {
    const output = await formatJson(before, compact);
    if (disposed || current !== revision) return;
    setText(output);
    if (!quiet) notify(compact ? "已压缩" : "已格式化");
  } catch (err) { if (!quiet) error.value = describeError(err); }
  finally { busy.value = false; if (!quiet) void nextTick(() => editor.value?.focus()); }
}
async function copy(value = text.value): Promise<void> {
  if (!value) return;
  menu.value = null;
  try { await copyText(value); notify("已复制到剪贴板"); }
  catch (err) { error.value = describeError(err); }
}
async function transform(operation: "escape" | "unescape" | "typescript"): Promise<void> {
  if (busy.value || !hasText.value) return;
  busy.value = true;
  menu.value = null;
  const current = revision;
  try {
    const result = await transformJson(text.value, operation);
    if (disposed || current !== revision) return;
    if (operation === "typescript") {
      typeOutput.value = result;
      await nextTick();
      typeBack.value?.focus();
    } else {
      setText(result);
      notify(operation === "escape" ? "已转义为 JSON 字符串" : "已反转义");
      void nextTick(() => editor.value?.focus());
    }
  } catch (err) { error.value = describeError(err); }
  finally { busy.value = false; }
}
async function importClipboard(quiet = false): Promise<void> {
  const current = revision;
  menu.value = null;
  if (busy.value) return;
  busy.value = true;
  try {
    const clipboard = await readClipboardText();
    const formatted = await formatJson(clipboard, false);
    if (disposed || current !== revision) return;
    resetFilter(false);
    setText(formatted);
    if (!quiet) notify("已读取剪贴板中的 JSON");
  } catch (err) { if (!quiet) error.value = describeError(err); }
  finally { busy.value = false; void nextTick(() => editor.value?.focus()); }
}
function example(): void {
  resetFilter(false);
  menu.value = null;
  setText('{\n    "z": 123456789012345678901234567890,\n    "a": [\n        true,\n        null,\n        "中文"\n    ]\n}');
  error.value = "";
  void nextTick(() => editor.value?.focus());
}
function resetFilter(focus = true): void {
  clearTimeout(debounce);
  filterRevision++;
  expression.value = "";
  if (original.value !== null) setText(original.value);
  original.value = null;
  filtering.value = false;
  error.value = "";
  if (focus) void nextTick(() => editor.value?.focus());
}
function adoptFilter(): void {
  clearTimeout(debounce);
  filterRevision++;
  expression.value = "";
  original.value = null;
  filtering.value = false;
  notify("过滤结果已作为新的编辑内容；可用撤销恢复");
  void nextTick(() => editor.value?.focus());
}
function scheduleFilter(): void {
  filterRevision++;
  clearTimeout(debounce);
  if (!expression.value.trim() || expression.value.trim() === "this") {
    if (original.value !== null) setText(original.value);
    original.value = null;
    filtering.value = false;
    error.value = "";
    return;
  }
  filtering.value = true;
  debounce = setTimeout(() => { void applyFilter(); }, 220);
}
async function applyFilter(): Promise<void> {
  clearTimeout(debounce);
  if (!expression.value.trim() || expression.value.trim() === "this") return;
  const request = ++filterRevision;
  const current = revision;
  const source = original.value ?? text.value;
  filtering.value = true;
  try {
    const output = await filterJson(source, expression.value);
    if (disposed || request !== filterRevision || current !== revision) return;
    if (original.value === null) original.value = source;
    setText(output);
    error.value = "";
    message.value = "";
  } catch (err) { if (request === filterRevision && current === revision) error.value = describeError(err); }
  finally { if (request === filterRevision) filtering.value = false; }
}
watch(expression, scheduleFilter);
function closeTypes(): void { typeOutput.value = null; void nextTick(() => editor.value?.focus()); }
function escape(): void {
  if (menu.value) closeMenu();
  else if (typeOutput.value !== null) closeTypes();
  else if (expression.value || original.value !== null) resetFilter();
  else void hidePanel();
}
function onKeydown(event: KeyboardEvent): void {
  if (event.isComposing || event.defaultPrevented) return;
  if (event.key === "Escape") { event.preventDefault(); escape(); }
  else if ((event.ctrlKey || event.metaKey) && event.key === "Enter") { event.preventDefault(); void format(); }
}
function onPointer(event: PointerEvent): void {
  if (!(event.target instanceof Element) || !event.target.closest(".menu-anchor")) menu.value = null;
}
onMounted(async () => {
  window.addEventListener("keydown", onKeydown);
  window.addEventListener("pointerdown", onPointer);
  try {
    const off = await onEnter(query => {
      if (query && !text.value) { setText(query); void format(false, true); }
      if (!initialized) {
        initialized = true;
        if (!text.value) void importClipboard(true);
      }
      if (expression.value.trim()) scheduleFilter();
      void nextTick(() => editor.value?.focus());
    });
    const offLeave = await onLeave(() => {
      clearTimeout(debounce); clearTimeout(messageTimer);
      filterRevision++; filtering.value = false; message.value = ""; menu.value = null;
    });
    const offKey = await onKey(key => { if (key === "Escape") escape(); });
    if (disposed) { off(); offLeave(); offKey(); return; }
    unlisteners.push(off, offLeave, offKey);
    await ready();
  } catch (err) { error.value = describeError(err); }
});
onUnmounted(() => {
  disposed = true;
  filterRevision++;
  unlisteners.forEach(off => off());
  clearTimeout(debounce);
  clearTimeout(messageTimer);
  window.removeEventListener("keydown", onKeydown);
  window.removeEventListener("pointerdown", onPointer);
});
</script>

<template>
  <main class="json-tool">
    <section v-show="typeOutput === null" class="code-area" aria-label="JSON 编辑器">
      <JsonEditor ref="editor" v-model="text" :readonly="busy || original !== null" :wrap="wrap"
        @edit="changed" @paste="format(false, true)" @format="format()" @escape="escape" />
    </section>
    <section v-if="typeOutput !== null" class="types-view" aria-label="TypeScript 类型">
      <header><button ref="typeBack" @click="closeTypes"><EditorIcon name="back" />返回 JSON</button><span>TypeScript 类型</span><button @click="copy(typeOutput!)"><EditorIcon name="copy" />复制类型</button></header>
      <pre tabindex="0">{{ typeOutput }}</pre>
    </section>
    <div v-if="error || message || original !== null || filtering" class="feedback" :class="{ error: !!error }">
      <span :role="error ? 'alert' : 'status'">{{ error || message || (filtering ? "正在过滤…" : "过滤结果 · 只读预览") }}</span>
      <button v-if="original !== null && !filtering && !error" @click="adoptFilter">采用结果</button>
      <button v-if="error || message" class="close-feedback" aria-label="关闭提示" @click="error = ''; message = ''"><EditorIcon name="close" /></button>
    </div>
    <footer v-if="typeOutput === null" class="toolbar" aria-label="JSON 操作">
      <button class="root-button" title="返回原始 JSON" :disabled="original === null && !expression" @click="resetFilter()">this</button>
      <div class="filter-field">
        <input ref="filterInput" v-model="expression" aria-label="过滤 JSON" title="过滤，例如 .key.subkey、[0][1]、.map(x=>x.val)"
          placeholder='过滤，例如 .key.subkey、[0][1]、.map(x=>x.val)'
          autocomplete="off" spellcheck="false" @keydown.enter.prevent="applyFilter" />
        <button v-if="expression" class="clear-filter" title="清除过滤" aria-label="清除过滤" @click="resetFilter(false); filterInput?.focus()"><EditorIcon name="close" /></button>
      </div>
      <div class="tools">
        <button class="tool format-button" title="格式化 · Ctrl / ⌘ Enter" aria-label="格式化 JSON" :disabled="busy || !hasText" @click="format()"><EditorIcon name="format" /><span>格式化</span></button>
        <button class="tool" title="全部折叠" aria-label="全部折叠" :disabled="!hasText" @click="editor?.fold()"><EditorIcon name="fold" /></button>
        <button class="tool" title="全部展开" aria-label="全部展开" :disabled="!hasText" @click="editor?.unfold()"><EditorIcon name="unfold" /></button>
        <button class="tool" title="自动换行" aria-label="自动换行" :aria-pressed="wrap" @click="wrap = !wrap"><EditorIcon name="wrap" /></button>
        <span class="separator" />
        <button class="tool" title="压缩 JSON" aria-label="压缩 JSON" :disabled="busy || !hasText" @click="format(true)"><EditorIcon name="compress" /></button>
        <div class="menu-anchor" @focusout="menuFocusout">
          <button class="tool" title="转义 / 反转义" aria-label="转义操作" aria-haspopup="menu" aria-controls="quote-menu" :aria-expanded="menu === 'quote'" :disabled="busy || !hasText" @click="toggleMenu('quote', $event)"><EditorIcon name="quote" /></button>
          <div v-if="menu === 'quote'" id="quote-menu" class="popup" role="menu" aria-label="转义操作" @keydown="menuKeydown">
            <button role="menuitem" @click="transform('escape')">转义为 JSON 字符串</button>
            <button role="menuitem" @click="transform('unescape')">反转义为原文</button>
          </div>
        </div>
        <button class="tool" title="生成 TypeScript 类型" aria-label="生成 TypeScript 类型" :disabled="busy || !hasText" @click="transform('typescript')"><EditorIcon name="code" /></button>
        <button class="tool" title="复制当前内容" aria-label="复制 JSON" :disabled="busy || !hasText" @click="copy()"><EditorIcon name="copy" /></button>
        <div class="menu-anchor" @focusout="menuFocusout">
          <button class="tool more-button" title="更多操作" aria-label="更多 JSON 操作" aria-haspopup="menu" aria-controls="more-menu" :aria-expanded="menu === 'more'" @click="toggleMenu('more', $event)"><EditorIcon name="more" /></button>
          <div v-if="menu === 'more'" id="more-menu" class="popup" role="menu" aria-label="更多 JSON 操作" @keydown="menuKeydown">
            <button role="menuitem" :disabled="busy" @click="importClipboard()">读取剪贴板 JSON</button>
            <button role="menuitem" :disabled="busy" @click="example">填入示例</button>
            <button role="menuitem" :disabled="busy || !text" @click="resetFilter(false); setText(''); menu = null; editor?.focus()">清空编辑区（可撤销）</button>
          </div>
        </div>
      </div>
    </footer>
  </main>
</template>

<style>
.json-tool { height: 100vh; display: flex; flex-direction: column; position: relative; border-top: 1px solid var(--ui-line); }
.code-area { flex: 1; min-height: 0; overflow: hidden; }
.toolbar { height: 46px; display: flex; align-items: stretch; flex: none; background: var(--ui-surface-subtle); border-top: 1px solid var(--ui-line); }
.root-button { width: 48px; flex: none; border: 0; border-radius: 0; border-right: 1px solid var(--ui-line); color: var(--ui-muted); background: transparent; font: 15px var(--ui-mono); }
.root-button:disabled { opacity: 1; }
.root-button:not(:disabled):hover { color: var(--ui-accent); background: var(--ui-accent-soft); }
.filter-field { flex: 1; min-width: 80px; position: relative; background: var(--ui-surface); }
.filter-field input { width: 100%; height: 100%; border: 0; color: var(--ui-text); background: transparent; padding: 0 30px 0 12px; outline: none; font: 13px var(--ui-mono); }
.filter-field input:focus { box-shadow: inset 0 -2px var(--ui-accent); }
.filter-field input::placeholder { color: var(--ui-muted); }
.clear-filter { position: absolute; right: 2px; top: 7px; width: 28px; height: 32px; padding: 0; display: grid; place-items: center; background: transparent; border: 0; color: var(--ui-muted); }
.clear-filter svg { width: 15px; height: 15px; }
.tools { display: flex; align-items: center; padding: 0 5px; gap: 2px; }
.tool { width: 32px; height: 34px; border: 0; border-radius: var(--ui-radius); background: transparent; color: var(--ui-muted); display: grid; place-items: center; padding: 0; }
.tool.format-button { width: 78px; display: flex; align-items: center; justify-content: center; gap: 5px; color: var(--ui-accent); font-size: 12px; }
.tool svg { width: 19px; height: 19px; }
.tool:not(:disabled):hover, .tool[aria-expanded=true], .tool[aria-pressed=true] { background: var(--ui-hover); color: var(--ui-accent); }
.separator { height: 24px; width: 1px; background: var(--ui-line); margin: 0 3px; }
.menu-anchor { position: relative; }
.popup { position: absolute; bottom: 42px; right: 0; width: 196px; padding: 5px; background: var(--ui-surface); box-shadow: var(--ui-shadow-menu); border-radius: 7px; z-index: 30; }
.popup button { display: block; width: 100%; padding: 10px 9px; text-align: left; border: 0; border-radius: 3px; background: transparent; color: var(--ui-text); font-size: 13px; }
.popup button:hover:not(:disabled) { background: var(--ui-accent-soft); }
.feedback { display: flex; align-items: center; gap: 8px; flex: none; min-height: 30px; padding: 5px 12px; background: var(--ui-accent-soft); border-top: 1px solid var(--ui-line); color: var(--ui-muted); font-size: 12px; }
.feedback > span { flex: 1; overflow-wrap: anywhere; }
.feedback.error { color: var(--ui-danger); background: var(--ui-danger-soft); border-color: var(--ui-danger-soft); }
.feedback button { border: 0; background: transparent; color: inherit; font-size: 12px; padding: 3px 5px; white-space: nowrap; }
.close-feedback { display: grid; place-items: center; min-width: 28px; min-height: 28px; }
.close-feedback svg { width: 14px; height: 14px; }
.types-view { display: flex; flex-direction: column; flex: 1; min-height: 0; }
.types-view header { display: flex; align-items: center; gap: 18px; padding: 8px 14px; background: var(--ui-surface-subtle); color: var(--ui-muted); font-size: 12px; }
.types-view header button { display: flex; align-items: center; gap: 6px; border: 0; color: var(--ui-accent); background: transparent; padding: 4px; }
.types-view header button:last-child { margin-left: auto; }
.types-view header svg { width: 16px; height: 16px; }
.types-view pre { flex: 1; margin: 0; padding: 18px 22px; overflow: auto; white-space: pre-wrap; overflow-wrap: anywhere; font: 15px/1.65 var(--ui-mono); color: var(--ui-code-string); }
@media (max-width: 680px) {
  .toolbar { height: auto; display: grid; grid-template-columns: 48px minmax(0, 1fr); grid-template-rows: 40px 42px; }
  .tools { grid-column: 1 / -1; justify-content: flex-end; padding: 0 8px; border-top: 1px solid var(--ui-line); gap: 4px; }
  .clear-filter { top: 4px; }
}
</style>
