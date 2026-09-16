<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref } from "vue";
import {
  listPlugins, initializePlugins, openPlugin, queryPlugin, sendPluginKey,
  hidePlugins, hidePanel, startPanelDrag, onPluginActivated, onRuntimeError, onFocusSearch, type PluginInfo, type Activation,
} from "./api/plugins";
import SettingsPane from "./components/SettingsPane.vue";

const plugins = ref<PluginInfo[]>([]);
const activePluginId = ref("");
const activePlugin = computed(() => plugins.value.find(p => p.id === activePluginId.value));
const query = ref("");
const searchInput = ref<HTMLInputElement | null>(null);
const runtimeError = ref("");
const loading = ref(true);
const view = ref<"host" | "settings">("host");
const settingsPane = ref<InstanceType<typeof SettingsPane> | null>(null);
let revision = -1;
let disposed = false;
const unlisteners: Array<() => void> = [];

function describeError(err: unknown): string { return err instanceof Error ? err.message : String(err); }
function syncActive(active: Activation): void {
  if (active.revision < revision) return;
  revision = active.revision;
  activePluginId.value = active.pluginId;
  query.value = active.query;
  view.value = "host";
  runtimeError.value = "";
  if (activePlugin.value?.searchPlaceholder) void nextTick(() => searchInput.value?.focus());
}

async function selectPlugin(event: Event): Promise<void> {
  const id = (event.target as HTMLSelectElement).value;
  try {
    const active = await openPlugin(id);
    if (active) syncActive(active);
  } catch (err) { runtimeError.value = describeError(err); }
}
async function search(): Promise<void> {
  try { await queryPlugin(activePluginId.value, query.value); }
  catch (err) { runtimeError.value = describeError(err); }
}
function onInputKeydown(event: KeyboardEvent): void {
  if (event.isComposing || event.keyCode === 229) return;
  const modifier = event.ctrlKey || event.metaKey;
  const input = event.target as HTMLInputElement;
  const selectedText = input.selectionStart !== input.selectionEnd;
  if (["ArrowDown", "ArrowUp", "Enter"].includes(event.key)
    || (event.altKey && ["ArrowLeft", "ArrowRight"].includes(event.key))
    || (modifier && ["Home", "End"].includes(event.key))
    || (modifier && event.key.toLowerCase() === "p")
    || (modifier && event.key.toLowerCase() === "c" && !selectedText)
    || (!query.value && event.key === "Delete")) {
    event.preventDefault();
    void sendPluginKey(activePluginId.value, event.key, modifier)
      .catch(err => { runtimeError.value = describeError(err); });
  }
}
async function enterSettings(): Promise<void> {
  try {
    await hidePlugins();
    view.value = "settings";
  } catch (err) { runtimeError.value = describeError(err); }
}
async function exitSettings(): Promise<void> {
  try {
    const active = await openPlugin(activePluginId.value, query.value);
    if (active) syncActive(active);
  } catch (err) { runtimeError.value = describeError(err); }
}
function onKeydown(event: KeyboardEvent): void {
  if (view.value === "settings") { void settingsPane.value?.onKeydown(event); return; }
  if (event.key === "Escape" && !event.isComposing) {
    event.preventDefault();
    if (activePluginId.value) void sendPluginKey(activePluginId.value, "Escape", false).catch(err => { runtimeError.value = describeError(err); });
    else void hidePanel();
  }
}
function dragWindow(event: MouseEvent): void {
  if (event.button !== 0 || !(event.target instanceof Element) || event.target.closest("button,input,select,textarea,a")) return;
  if (event.clientY < 64) void startPanelDrag().catch(err => { runtimeError.value = describeError(err); });
}
onMounted(async () => {
  window.addEventListener("keydown", onKeydown);
  try {
    const offActive = await onPluginActivated(syncActive);
    const offError = await onRuntimeError(error => { runtimeError.value = error; });
    const offSearch = await onFocusSearch(() => { searchInput.value?.focus(); searchInput.value?.select(); });
    if (disposed) { offActive(); offError(); offSearch(); return; }
    unlisteners.push(offActive, offError, offSearch);
    plugins.value = await listPlugins();
    syncActive(await initializePlugins());
  } catch (err) { runtimeError.value = describeError(err); }
  finally { loading.value = false; }
});
onUnmounted(() => {
  disposed = true;
  window.removeEventListener("keydown", onKeydown);
  unlisteners.forEach(off => off());
});
</script>

<template>
  <main class="app" @mousedown="dragWindow">
    <template v-if="view === 'host'">
      <header class="host-toolbar">
        <div class="plugin-picker">
          <span class="app-mark" :class="{ 'text-mark': activePlugin?.iconText }" aria-hidden="true"><span v-if="activePlugin?.iconText">{{ activePlugin.iconText }}</span><svg v-else viewBox="0 0 24 24"><path d="M9 5H5v16h14V5h-4M9 3h6v4H9zM8 12h8M8 16h6" /></svg></span>
          <select :value="activePluginId" aria-label="选择内置功能" :disabled="loading || plugins.length === 0" @change="selectPlugin">
            <option v-if="!plugins.length" value="">内置功能</option>
            <option v-for="plugin in plugins" :key="plugin.id" :value="plugin.id">{{ plugin.name }}</option>
          </select>
        </div>
        <div v-if="runtimeError" class="runtime-error" role="alert">
          <span>{{ runtimeError }}</span>
          <button class="clear-search" title="关闭错误提示" aria-label="关闭错误提示" @click="runtimeError = ''"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="m6 6 12 12M6 18 18 6" /></svg></button>
        </div>
        <div v-else-if="activePlugin?.searchPlaceholder" class="search-field">
          <svg class="search-icon" viewBox="0 0 24 24" aria-hidden="true"><circle cx="10.5" cy="10.5" r="6.5" /><path d="m16 16 4.5 4.5" /></svg>
          <input ref="searchInput" v-model="query" type="text"
            :placeholder="activePlugin.searchPlaceholder" :aria-label="activePlugin.searchPlaceholder"
            spellcheck="false" autocomplete="off" @input="search" @keydown="onInputKeydown" />
          <button v-if="query" class="clear-search" title="清空搜索" aria-label="清空搜索" @click="query = ''; search(); searchInput?.focus()">
            <svg viewBox="0 0 24 24" aria-hidden="true"><path d="m6 6 12 12M6 18 18 6" /></svg>
          </button>
        </div>
        <p v-else class="description">{{ activePlugin?.description }}</p>
        <button class="settings-button" title="设置快捷键" aria-label="设置快捷键" @click="enterSettings">
          <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 21v-7M4 10V3M12 21v-9M12 8V3M20 21v-5M20 12V3M1 14h6M9 8h6M17 16h6" /></svg>
        </button>
      </header>
      <p v-if="loading" class="empty" role="status">正在准备内置功能…</p>
      <p v-else-if="!plugins.length" class="empty">内置功能文件缺失，请重新构建或安装应用。</p>
    </template>
    <template v-else>
      <div v-if="runtimeError" class="settings-error" role="alert">{{ runtimeError }}</div>
      <SettingsPane ref="settingsPane" @exit="exitSettings" />
    </template>
  </main>
</template>

<style scoped>
.app { height: 100vh; display: flex; flex-direction: column; background: var(--ui-canvas); }
.host-toolbar { height: 64px; flex: none; padding: 10px 14px; display: flex; align-items: center; gap: 12px; }
.plugin-picker { height: 38px; flex: none; display: flex; align-items: center; gap: 8px; padding: 0 8px; border-radius: var(--ui-radius); background: var(--ui-hover); }
.app-mark { width: 28px; height: 28px; border-radius: var(--ui-radius-sm); color: var(--ui-on-accent); background: var(--ui-accent); display: grid; place-items: center; }
.app-mark svg { width: 18px; height: 18px; }
.app-mark.text-mark { background: var(--ui-text); font-size: 8px; font-weight: 700; }
select { max-width: 155px; min-height: 32px; padding: 4px 2px; color: var(--ui-text); background: transparent; border: 0; font-size: 13px; font-weight: 600; }
.settings-button, .clear-search { flex: none; width: 32px; height: 34px; display: grid; place-items: center; background: transparent; color: var(--ui-muted); border: 0; border-radius: 5px; }
.settings-button:hover, .clear-search:hover { color: var(--ui-accent); background: var(--ui-hover); }
svg { width: 19px; height: 19px; fill: none; stroke: currentColor; stroke-width: 1.7; stroke-linecap: round; stroke-linejoin: round; }
.search-field { flex: 1; min-width: 0; height: 40px; display: flex; align-items: center; gap: 8px; padding: 0 8px; border: 1px solid transparent; border-radius: var(--ui-radius); }
.search-field:focus-within { background: var(--ui-surface); border-color: var(--ui-accent); }
.search-icon { width: 17px; height: 17px; flex: none; color: var(--ui-muted); }
input { height: 36px; width: 100%; min-width: 0; padding: 0; color: var(--ui-text); background: transparent; border: 0; font-size: 15px; }
input:focus-visible { outline: none; /* The complete search field carries the focus border. */ }
.description { flex: 1; margin: 0; color: var(--ui-muted); font-size: 12px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.empty { margin: 40px 20px; color: var(--ui-muted); text-align: center; }
.runtime-error { flex: 1; min-width: 0; max-height: 44px; display: flex; align-items: center; gap: 8px; padding: 4px 8px; color: var(--ui-danger); background: var(--ui-danger-soft); border-radius: var(--ui-radius); font-size: 12px; }
.runtime-error > span { flex: 1; max-height: 36px; overflow: auto; overflow-wrap: anywhere; }
.settings-error { padding: 8px 16px; color: var(--ui-danger); background: var(--ui-danger-soft); overflow-wrap: anywhere; font-size: 12px; }
@media (max-width: 600px) { .host-toolbar { padding: 10px; gap: 8px; } .plugin-picker { gap: 6px; padding: 0 6px; } }
</style>
