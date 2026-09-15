<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref } from "vue";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { listPlugins, openPlugin, sendPluginKey, hidePlugins, type PluginInfo } from "./api/plugins";
import SettingsPane from "./components/SettingsPane.vue";

/**
 * 壳宿主:超级输入框 + 插件容器区(child webview 浮于下方区域)+ 设置。
 * 默认展示第一个 persistent 插件(第一方剪贴板);输入插件关键字 + 空格切换插件。
 */

const query = ref("");
const searchInput = ref<HTMLInputElement | null>(null);
const plugins = ref<PluginInfo[]>([]);
const runtimeError = ref("");
const activePluginId = ref("");

type View = "host" | "settings";
const view = ref<View>("host");
const settingsPane = ref<InstanceType<typeof SettingsPane> | null>(null);

const defaultPlugin = computed(() => plugins.value.find((plugin) => plugin.persistent));

function describeError(err: unknown): string {
  if (typeof err === "string") return err;
  if (err instanceof Error) return err.message;
  return String(err);
}

/** 去重哨兵:同一插件同一 query 不重复触发 enter 事件 */
let lastRoute = "";

/** 输入路由:首词命中插件关键字则进入该插件,否则回落默认插件(全文作为搜索词) */
async function routeQuery(value: string): Promise<void> {
  if (view.value !== "host" || plugins.value.length === 0) return;
  const firstWord = value.split(/\s+/)[0] ?? "";
  const keywordHit = value.includes(" ")
    ? plugins.value.find((plugin) =>
        plugin.keywords.some((kw) => kw.command === firstWord),
      )
    : undefined;
  if (keywordHit) {
    const rest = value.slice(firstWord.length).trim();
    await activate(keywordHit.id, rest);
  } else if (defaultPlugin.value) {
    await activate(defaultPlugin.value.id, value);
  }
}

async function activate(pluginId: string, queryText: string): Promise<void> {
  const routeKey = `${pluginId}\u{1}${queryText}`;
  if (routeKey === lastRoute) return;
  lastRoute = routeKey;
  activePluginId.value = pluginId;
  try {
    await openPlugin(pluginId, queryText);
    runtimeError.value = "";
  } catch (err) {
    runtimeError.value = `打开插件失败:${describeError(err)}`;
  }
}

/** 宿主输入框按下的导航/动作键转发给插件页面 */
function onInputKeydown(event: KeyboardEvent): void {
  // IME 组词态的按键(Enter 上屏、方向键选候选)不得触发面板行为
  if (event.isComposing || event.keyCode === 229) return;
  if (["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) {
    event.preventDefault();
    void sendPluginKey(event.key, event.ctrlKey);
    return;
  }
  if (event.key === "Enter") {
    event.preventDefault();
    void sendPluginKey("Enter", event.ctrlKey);
    return;
  }
  if (event.ctrlKey && event.key.toLowerCase() === "p") {
    // 阻止 webview 打印对话框
    event.preventDefault();
    void sendPluginKey("p", true);
  }
}

async function hidePanel(): Promise<void> {
  try {
    await getCurrentWindow().hide();
  } catch (err) {
    runtimeError.value = `隐藏窗口失败:${describeError(err)}`;
  }
}

async function enterSettings(): Promise<void> {
  view.value = "settings";
  // 插件 webview 是原生层,盖住宿主 DOM,必须显式隐藏设置页才可见
  try {
    await hidePlugins();
  } catch (err) {
    runtimeError.value = `隐藏插件失败:${describeError(err)}`;
  }
  await nextTick(); // SettingsPane 挂载后 ref 才非空,切视图后立即取会静默跳过 load
  await settingsPane.value?.load();
}

async function exitSettings(): Promise<void> {
  view.value = "host";
  // 重置去重哨兵,保证 routeQuery 一定重新 open 插件,恢复被隐藏的插件 webview
  lastRoute = "";
  void routeQuery("");
  void nextTick(() => searchInput.value?.focus());
}

function onWindowKeydown(event: KeyboardEvent): void {
  if (view.value === "settings") {
    void settingsPane.value?.onKeydown(event);
    return;
  }
  if (event.key === "Escape") {
    event.preventDefault();
    void hidePanel();
  }
}

function onWindowFocus(): void {
  query.value = "";
  lastRoute = "";
  void routeQuery("");
  void nextTick(() => searchInput.value?.focus());
}

onMounted(async () => {
  window.addEventListener("keydown", onWindowKeydown);
  window.addEventListener("focus", onWindowFocus);
  try {
    plugins.value = await listPlugins();
  } catch (err) {
    runtimeError.value = `加载插件列表失败:${describeError(err)}`;
  }
  await routeQuery("");
  void nextTick(() => searchInput.value?.focus());
});

onUnmounted(() => {
  window.removeEventListener("keydown", onWindowKeydown);
  window.removeEventListener("focus", onWindowFocus);
});
</script>

<template>
  <main class="app">
    <template v-if="view === 'host'">
      <header class="toolbar">
        <input
          ref="searchInput"
          v-model="query"
          class="search"
          type="text"
          placeholder="搜索剪贴板历史 · ↑↓ 选择 · 双击或 Enter 粘贴"
          aria-label="搜索剪贴板历史"
          spellcheck="false"
          autocomplete="off"
          @input="routeQuery(query)"
          @keydown="onInputKeydown"
        />
        <button class="gear-btn" title="设置" aria-label="设置" @click="enterSettings">
          <svg viewBox="0 0 24 24" aria-hidden="true">
            <path d="M4 21v-7M4 10V3M12 21v-9M12 8V3M20 21v-5M20 12V3M1 14h6M9 8h6M17 16h6" />
          </svg>
        </button>
      </header>
      <p v-if="runtimeError" class="error" role="alert">{{ runtimeError }}</p>
      <p v-if="plugins.length === 0" class="empty" role="status">
        没有已装载的插件;把含 plugin.json 的插件目录放入 plugins/ 后重启
      </p>
      <p v-else-if="!defaultPlugin" class="empty" role="status">
        没有默认(persistent)插件可用
      </p>
      <!-- 插件区:child webview 浮于此区域之上,空态提示仅在无插件覆盖时可见 -->
    </template>
    <SettingsPane v-else ref="settingsPane" @exit="exitSettings" />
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
  height: 34px;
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

.gear-btn:hover {
  color: #d7dae0;
}

.gear-btn svg {
  width: 16px;
  height: 16px;
  display: block;
}

.gear-btn path {
  fill: none;
  stroke: currentColor;
  stroke-width: 1.6;
  stroke-linecap: round;
  stroke-linejoin: round;
}

.error {
  margin: 8px 0 0;
  padding: 6px 10px;
  font-size: 12px;
  color: #d48a8a;
  background: #35262a;
  border-radius: 6px;
}

.empty {
  margin-top: 40px;
  text-align: center;
  color: #8b919c;
  font-size: 14px;
}
</style>
