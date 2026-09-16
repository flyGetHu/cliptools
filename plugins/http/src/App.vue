<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from "vue";
import CodeEditor from "@cliptools/code-editor";
import HttpIcon from "./components/HttpIcon.vue";
import PairEditor from "./components/PairEditor.vue";
import { cloneRequest, newRequest, pair, queryPairs, requestUrl, withQuery, type HttpRequest, type HttpResponse, type Pair, type SavedRequest, type Workspace } from "./model";
import { importCurl, exportCurl } from "./curl";
import * as host from "./api/host";

const request = ref<HttpRequest>(newRequest());
const history = ref<SavedRequest[]>([]), favorites = ref<SavedRequest[]>([]);
const response = ref<HttpResponse | null>(null), pretty = ref<string | null>(null);
const responseRequest = ref("");
const tab = ref<"params" | "headers" | "body" | "auth" | "settings">("params");
const responseTab = ref<"body" | "headers">("body"), raw = ref(false), wrap = ref(true);
const sidebar = ref(false), libraryTab = ref<"history" | "favorites">("history"), filter = ref("");
const importOpen = ref(false), curlText = ref(""), importError = ref("");
const savingFavorite = ref(false), favoriteName = ref(""), activeFavoriteId = ref("");
const deleteId = ref(""), confirmClear = ref(false);
const error = ref(""), message = ref(""), loading = ref(true), pendingId = ref("");
const cancelling = ref(false);
const urlInput = ref<HTMLInputElement | null>(null), importInput = ref<HTMLTextAreaElement | null>(null), nameInput = ref<HTMLInputElement | null>(null);
const bodyEditor = ref<InstanceType<typeof CodeEditor> | null>(null);
const libraryButton = ref<HTMLButtonElement | null>(null), librarySearch = ref<HTMLInputElement | null>(null);
const unlisteners: (() => void)[] = [];
let disposed = false, canPersist = false, revision = 0;
let saveTimer: ReturnType<typeof setTimeout> | undefined, noticeTimer: ReturnType<typeof setTimeout> | undefined;
let saveQueue = Promise.resolve();
watch(sidebar, async open => {
  if (!open) return;
  await nextTick();
  if (!disposed && sidebar.value) librarySearch.value?.focus();
});
function closeLibrary(): void { sidebar.value = false; libraryButton.value?.focus(); }
const busy = computed(() => !!pendingId.value);
const params = ref<Pair[]>([]);
let editingParams = false;
watch(() => request.value.url, url => { if (!editingParams) params.value = queryPairs(url); }, { flush: "sync" });
const enabledCount = (rows: Pair[]) => rows.filter(row => row.enabled && row.name).length;
const displayedBody = computed(() => raw.value ? response.value?.body ?? "" : pretty.value ?? response.value?.body ?? "");
const responseJson = computed(() => pretty.value !== null);
const staleResponse = computed(() => response.value && responseRequest.value !== JSON.stringify(request.value));
const list = computed(() => (libraryTab.value === "history" ? history.value : favorites.value).filter(item =>
  `${item.name} ${item.request.url} ${item.request.method}`.toLocaleLowerCase().includes(filter.value.toLocaleLowerCase())));
const hasJsonBody = computed(() => request.value.headers.some(h => h.enabled && h.name.toLowerCase() === "content-type" && /json/i.test(h.value)));
const sizeLabel = (size: number) => size < 1024 ? `${size} B` : size < 1024 ** 2 ? `${(size / 1024).toFixed(1)} KB` : `${(size / 1024 ** 2).toFixed(1)} MB`;
const timeLabel = (time: number) => new Date(time).toLocaleString("zh-CN", { month: "2-digit", day: "2-digit", hour: "2-digit", minute: "2-digit" });
const describe = (err: unknown) => err instanceof Error ? err.message : String(err);
function notify(text: string): void {
  message.value = text; clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => { message.value = ""; }, 3200);
}
function snapshot(): Workspace { return JSON.parse(JSON.stringify({ version: 1, draft: request.value, history: history.value, favorites: favorites.value })); }
function persist(): void {
  clearTimeout(saveTimer);
  if (!canPersist || disposed) return;
  const data = snapshot();
  saveQueue = saveQueue.then(() => host.saveWorkspace(data)).catch(err => { error.value = `本地保存失败：${describe(err)}`; });
}
watch([request, history, favorites], () => {
  revision++;
  if (canPersist) { clearTimeout(saveTimer); saveTimer = setTimeout(persist, 500); }
}, { deep: true, flush: "sync" });
function changeParams(rows: Pair[]): void {
  params.value = rows; editingParams = true;
  request.value.url = withQuery(request.value.url, rows);
  editingParams = false;
}
function resetResponse(): void { response.value = null; pretty.value = null; error.value = ""; }
function adopt(value: HttpRequest, favoriteId = ""): void {
  request.value = cloneRequest(value); activeFavoriteId.value = favoriteId; resetResponse();
  sidebar.value = false; importOpen.value = false; savingFavorite.value = false;
  tab.value = value.bodyType !== "none" ? "body" : value.headers.length ? "headers" : "params";
  void nextTick(() => urlInput.value?.focus());
}
function newDraft(): void { if (!busy.value) { adopt(newRequest()); persist(); } }
function imported(text: string): boolean {
  try { adopt(importCurl(text)); notify("已导入 cURL，可编辑后发送"); importError.value = ""; return true; }
  catch (err) { importError.value = describe(err); return false; }
}
function pasteUrl(event: ClipboardEvent): void {
  const text = event.clipboardData?.getData("text") ?? "";
  if (!/^\s*curl(?:\.exe)?\s/i.test(text)) return;
  event.preventDefault();
  if (!imported(text)) { curlText.value = text; importOpen.value = true; void nextTick(() => importInput.value?.focus()); }
}
async function openImport(): Promise<void> {
  importOpen.value = !importOpen.value; importError.value = "";
  if (!importOpen.value) return;
  await host.focusPanel(); await nextTick(); importInput.value?.focus();
}
async function importClipboard(): Promise<void> {
  const current = revision;
  try {
    const text = await host.readClipboard();
    if (current !== revision) return;
    if (!imported(text)) { curlText.value = text; importOpen.value = true; await nextTick(); importInput.value?.focus(); }
  } catch (err) { error.value = describe(err); }
}
async function copy(text: string, success = "已复制"): Promise<void> {
  try { await host.copyText(text); notify(success); } catch (err) { error.value = describe(err); }
}
function setBodyType(event: Event): void {
  request.value.bodyType = (event.target as HTMLSelectElement).value as HttpRequest["bodyType"];
  const contentType = request.value.headers.find(h => h.name.toLowerCase() === "content-type");
  if (request.value.bodyType === "form") {
    if (contentType) { contentType.value = "application/x-www-form-urlencoded"; contentType.enabled = true; }
    else request.value.headers.push(pair("Content-Type", "application/x-www-form-urlencoded"));
  } else if (request.value.bodyType === "raw" && (!contentType || contentType.value === "application/x-www-form-urlencoded")) {
    if (contentType) contentType.value = "application/json";
    else request.value.headers.push(pair("Content-Type", "application/json"));
  }
}
async function formatBody(): Promise<void> {
  const text = request.value.body, current = revision;
  try { const formatted = await host.formatJson(text); if (current === revision) request.value.body = formatted; }
  catch (err) { error.value = describe(err); }
}
function trimHistory(): void {
  history.value = history.value.slice(0, 100);
  while (history.value.length > 1 && JSON.stringify(history.value).length > 8 * 1024 * 1024) history.value.pop();
}
async function send(): Promise<void> {
  if (busy.value || loading.value || !request.value.url.trim()) return;
  if (/^\s*curl(?:\.exe)?\s/i.test(request.value.url) && !imported(request.value.url)) { error.value = importError.value; return; }
  request.value.url = requestUrl(request.value.url);
  const sent = cloneRequest(request.value), id = crypto.randomUUID();
  pendingId.value = id; cancelling.value = false; resetResponse(); responseTab.value = "body"; raw.value = false;
  responseRequest.value = JSON.stringify(sent); persist();
  try {
    const result = await host.sendRequest(id, sent);
    if (disposed || pendingId.value !== id) return;
    response.value = result;
    history.value.unshift({ id, name: sent.url, request: sent, time: Date.now(), status: result.status });
    trimHistory(); persist();
    if (!result.isBinary && !result.truncated && result.body.trim()) {
      try { const formatted = await host.formatJson(result.body); if (pendingId.value === id && !disposed) pretty.value = formatted; } catch { /* 普通文本保持原样 */ }
    }
  } catch (err) {
    if (pendingId.value === id && !disposed) error.value = describe(err);
  } finally { if (pendingId.value === id) { pendingId.value = ""; cancelling.value = false; } }
}
async function cancel(): Promise<void> {
  if (!pendingId.value || cancelling.value) return;
  cancelling.value = true;
  try { await host.cancelRequest(pendingId.value); }
  catch (err) { error.value = describe(err); cancelling.value = false; }
}
function startFavorite(): void {
  savingFavorite.value = !savingFavorite.value;
  favoriteName.value = favorites.value.find(item => item.id === activeFavoriteId.value)?.name ?? request.value.url;
  void nextTick(() => { nameInput.value?.focus(); nameInput.value?.select(); });
}
function saveFavorite(): void {
  if (!favoriteName.value.trim()) return;
  const existing = favorites.value.findIndex(item => item.id === activeFavoriteId.value);
  if (existing < 0 && favorites.value.length >= 50) { error.value = "收藏已达 50 条，请先整理已有收藏"; return; }
  const entry: SavedRequest = { id: existing >= 0 ? activeFavoriteId.value : crypto.randomUUID(), name: favoriteName.value.trim(), request: cloneRequest(request.value), time: Date.now() };
  if (existing >= 0) favorites.value.splice(existing, 1, entry); else favorites.value.unshift(entry);
  activeFavoriteId.value = entry.id; savingFavorite.value = false; persist(); notify(existing >= 0 ? "已更新收藏" : "已收藏到本机");
}
function removeItem(id: string): void {
  if (libraryTab.value === "history") history.value = history.value.filter(item => item.id !== id);
  else { favorites.value = favorites.value.filter(item => item.id !== id); if (activeFavoriteId.value === id) activeFavoriteId.value = ""; }
  deleteId.value = ""; persist();
}
function escape(): void {
  if (importOpen.value) importOpen.value = false;
  else if (savingFavorite.value) savingFavorite.value = false;
  else if (deleteId.value || confirmClear.value) { deleteId.value = ""; confirmClear.value = false; }
  else if (sidebar.value) closeLibrary();
  else { persist(); void host.hidePanel().catch(err => { error.value = describe(err); }); }
}
function keydown(event: KeyboardEvent): void {
  if (event.isComposing || event.defaultPrevented) return;
  if (event.key === "Escape") { event.preventDefault(); escape(); }
  else if ((event.ctrlKey || event.metaKey) && event.key === "Enter") { event.preventDefault(); if (importOpen.value) imported(curlText.value); else void send(); }
  else if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "l") { event.preventDefault(); urlInput.value?.focus(); urlInput.value?.select(); }
  else if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "s") { event.preventDefault(); if (request.value.url) startFavorite(); }
}
onMounted(async () => {
  window.addEventListener("keydown", keydown);
  try {
    const saved = await host.loadWorkspace();
    if (saved) {
      if (saved.version !== 1 || !saved.draft?.auth || !Array.isArray(saved.history) || !Array.isArray(saved.favorites)) throw new Error("本地请求数据格式无效");
      request.value = saved.draft; history.value = saved.history; favorites.value = saved.favorites;
    }
    canPersist = true;
  } catch (err) { error.value = `读取本地数据失败：${describe(err)}。本次不会覆盖已有数据。`; }
  finally { loading.value = false; }
  try {
    const listeners = await Promise.all([
      host.onEnter(() => { void host.focusPanel().then(() => nextTick(() => urlInput.value?.focus())).catch(err => { error.value = describe(err); }); }),
      host.onLeave(() => { persist(); sidebar.value = false; savingFavorite.value = false; importOpen.value = false; clearTimeout(noticeTimer); message.value = ""; }),
      host.onKey((key, ctrl) => { if (key === "Escape") escape(); else if (key === "Enter" && ctrl) void send(); }),
    ]);
    if (disposed) { listeners.forEach(off => off()); return; }
    unlisteners.push(...listeners); await host.ready();
  } catch (err) { error.value = describe(err); }
});
onUnmounted(() => { persist(); disposed = true; clearTimeout(saveTimer); clearTimeout(noticeTimer); unlisteners.forEach(off => off()); window.removeEventListener("keydown", keydown); if (pendingId.value) void host.cancelRequest(pendingId.value); });
</script>

<template>
  <main class="http-tool" :aria-busy="loading">
    <form class="request-bar" @submit.prevent="send">
      <select v-model="request.method" class="method" aria-label="请求方法" :disabled="loading || busy">
        <option v-for="method in ['GET', 'POST', 'PUT', 'PATCH', 'DELETE', 'HEAD', 'OPTIONS']" :key="method">{{ method }}</option>
        <option v-if="!['GET', 'POST', 'PUT', 'PATCH', 'DELETE', 'HEAD', 'OPTIONS'].includes(request.method)">{{ request.method }}</option>
      </select>
      <input ref="urlInput" v-model="request.url" class="url-input" aria-label="请求 URL 或 cURL" placeholder="输入 URL，或直接粘贴 cURL" spellcheck="false" :disabled="loading || busy" @paste="pasteUrl" />
      <button v-if="busy" class="send-button cancel" type="button" :disabled="cancelling" @click="cancel"><HttpIcon name="stop" />{{ cancelling ? '取消中' : '取消' }}</button>
      <button v-else class="send-button" type="submit" :disabled="loading || !request.url.trim()" title="发送请求（Ctrl / ⌘ + Enter）"><HttpIcon name="send" />发送</button>
    </form>
    <div class="action-bar">
      <button ref="libraryButton" :aria-expanded="sidebar" aria-controls="request-library" @click="sidebar = !sidebar"><HttpIcon name="history" />历史 / 收藏</button>
      <span class="divider" />
      <button :disabled="busy || loading" :aria-expanded="importOpen" @click="openImport().catch(err => error = describe(err))"><HttpIcon name="code" />导入 cURL</button>
      <button class="icon-button" :disabled="busy || loading" title="从剪贴板导入 cURL" aria-label="从剪贴板导入 cURL" @click="importClipboard"><HttpIcon name="paste" /></button>
      <span class="spacer" />
      <button class="icon-button" :disabled="busy || loading" title="新建请求" aria-label="新建请求" @click="newDraft"><HttpIcon name="plus" /></button>
      <button class="icon-button" :disabled="!request.url || loading" title="复制为 cURL（Bash）" aria-label="复制为 cURL" @click="copy(exportCurl(request), '已复制 cURL（Bash）')"><HttpIcon name="copy" /></button>
      <button :disabled="!request.url || loading" :aria-expanded="savingFavorite" title="收藏请求（Ctrl / ⌘ + S）" @click="startFavorite"><HttpIcon name="star" />{{ activeFavoriteId ? '更新收藏' : '收藏' }}</button>
    </div>
    <form v-if="savingFavorite" class="save-bar" @submit.prevent="saveFavorite">
      <label for="favorite-name">名称</label><input id="favorite-name" ref="nameInput" v-model="favoriteName" maxlength="100" placeholder="例如：本地用户查询" />
      <button type="submit" class="small-primary" :disabled="!favoriteName.trim()">保存</button><button type="button" @click="savingFavorite = false">取消</button>
    </form>
    <div v-if="error" role="alert" class="feedback error"><span>{{ error }}</span><button class="icon-button" title="关闭提示" aria-label="关闭错误提示" @click="error = ''"><HttpIcon name="close" /></button></div>
    <div v-else-if="message" role="status" class="feedback">{{ message }}</div>

    <section v-if="importOpen" class="import-view" aria-label="导入 cURL">
      <div class="section-heading"><strong>导入 cURL</strong><button class="icon-button" aria-label="关闭 cURL 导入" @click="importOpen = false"><HttpIcon name="close" /></button></div>
      <p>粘贴一个完整请求。支持 Bash 引号与续行，以及 Windows CMD 的 ^ 续行。</p>
      <textarea ref="importInput" v-model="curlText" aria-label="cURL 命令" spellcheck="false" placeholder="curl 'http://localhost:3000/api/users'" />
      <p v-if="importError" class="import-error" role="alert">{{ importError }}</p>
      <div class="import-footer"><span>仅解析请求内容；导入后点击发送。</span><button class="small-primary" :disabled="!curlText.trim()" @click="imported(curlText)">导入请求</button></div>
    </section>

    <div v-else class="workbench">
      <section class="request-section" aria-label="请求设置">
        <nav class="tabs" aria-label="请求设置标签">
          <button v-for="item in [{ id: 'params', label: 'Params', count: params.length }, { id: 'headers', label: 'Headers', count: enabledCount(request.headers) }, { id: 'body', label: 'Body', count: request.bodyType !== 'none' ? 1 : 0 }, { id: 'auth', label: '认证', count: request.auth.kind !== 'none' ? 1 : 0 }, { id: 'settings', label: '设置', count: 0 }]" :key="item.id" :aria-pressed="tab === item.id" @click="tab = item.id as typeof tab">{{ item.label }}<span v-if="item.count" class="count">{{ item.count }}</span></button>
        </nav>
        <div class="request-content">
          <PairEditor v-if="tab === 'params'" :model-value="params" label="参数" @update:model-value="changeParams" />
          <PairEditor v-else-if="tab === 'headers'" v-model="request.headers" label="请求头" />
          <div v-else-if="tab === 'body'" class="body-panel">
            <div class="body-options"><select :value="request.bodyType" aria-label="请求体类型" @change="setBodyType"><option value="none">无请求体</option><option value="raw">Raw · JSON / 文本</option><option value="form">Form URL Encoded</option></select><button v-if="request.bodyType === 'raw'" :disabled="!request.body" @click="formatBody">格式化 JSON</button></div>
            <CodeEditor v-if="request.bodyType === 'raw'" ref="bodyEditor" v-model="request.body" :readonly="false" :wrap="true" :language="hasJsonBody ? 'json' : 'text'" label="请求正文" hint="输入请求正文" compact @format="send" @escape="escape" />
            <div v-else-if="request.bodyType === 'form'" class="scroll-area"><PairEditor v-model="request.form" label="表单项" /></div>
            <p v-else class="quiet-state">此请求不发送正文。需要提交 JSON 时，选择 Raw。</p>
          </div>
          <div v-else-if="tab === 'auth'" class="fields">
            <label>认证方式<select v-model="request.auth.kind" aria-label="认证方式"><option value="none">无认证 / 使用 Headers</option><option value="bearer">Bearer Token</option><option value="basic">Basic Auth</option></select></label>
            <label v-if="request.auth.kind === 'bearer'">Token<input v-model="request.auth.token" type="password" autocomplete="off" spellcheck="false" placeholder="输入 Bearer Token" /></label>
            <template v-if="request.auth.kind === 'basic'"><label>用户名<input v-model="request.auth.username" autocomplete="off" /></label><label>密码<input v-model="request.auth.password" type="password" autocomplete="off" /></label></template>
            <p class="field-note">请求随草稿、历史与收藏保存在本机。</p>
          </div>
          <div v-else class="fields">
            <label>超时（秒）<input :value="request.timeoutMs / 1000" type="number" min="0.1" max="300" step="0.1" @change="request.timeoutMs = Number(($event.target as HTMLInputElement).value) * 1000" /></label>
            <label class="check-field"><input v-model="request.followRedirects" type="checkbox" />跟随重定向（最多 10 次）</label>
            <label class="check-field"><input v-model="request.insecure" type="checkbox" />允许无效 HTTPS 证书（仅用于调试）</label>
            <p class="field-note">直接连接服务，不使用系统代理。响应最多显示 4 MB。</p>
          </div>
        </div>
      </section>
      <section class="response-section" aria-label="响应结果" :aria-busy="busy">
        <header class="response-heading"><strong>响应</strong><template v-if="response"><span class="status" :class="{ bad: response.status >= 400 }">{{ response.status }} {{ response.statusText }}</span><span>{{ response.durationMs }} ms</span><span>{{ sizeLabel(response.size) }}</span></template><span v-if="busy" class="loading-label">请求中…</span><span v-if="staleResponse" class="stale">请求已修改</span></header>
        <template v-if="response">
          <div class="response-tools"><nav class="tabs" aria-label="响应标签"><button :aria-pressed="responseTab === 'body'" @click="responseTab = 'body'">Body</button><button :aria-pressed="responseTab === 'headers'" @click="responseTab = 'headers'">Headers <span class="count">{{ response.headers.length }}</span></button></nav><span class="spacer" /><template v-if="responseTab === 'body' && !response.isBinary"><button v-if="responseJson" :aria-pressed="!raw" @click="raw = !raw">{{ raw ? '格式化' : '原文' }}</button><button :aria-pressed="wrap" @click="wrap = !wrap">换行</button><button class="icon-button" :disabled="!displayedBody" title="复制响应" aria-label="复制响应" @click="copy(displayedBody)"><HttpIcon name="copy" /></button></template></div>
          <div v-if="response.truncated" class="limit-notice">响应超过 4 MB，已截断；显示大小为已读取部分。</div>
          <div v-if="responseTab === 'headers'" class="response-headers"><dl><template v-for="(header, i) in response.headers" :key="i"><dt>{{ header.name }}</dt><dd>{{ header.value }}</dd></template></dl><p class="final-url">最终 URL：{{ response.url }}</p></div>
          <p v-else-if="response.isBinary" class="quiet-state">收到二进制响应（{{ sizeLabel(response.size) }}），可在 Headers 查看内容类型。</p>
          <p v-else-if="!response.body" class="quiet-state">请求已完成，响应正文为空。</p>
          <div v-else class="response-code"><CodeEditor :model-value="displayedBody" :readonly="true" :wrap="wrap" :language="responseJson ? 'json' : 'text'" label="响应正文" hint="" compact @escape="escape" @format="send" /></div>
        </template>
        <div v-else class="response-empty"><HttpIcon :name="busy ? 'arrow' : 'code'" /><p>{{ busy ? '正在等待服务响应' : '发送请求，查看响应' }}</p><span>{{ busy ? '可以取消请求，或切换到其他工具。' : '支持 localhost、局域网及 HTTPS 接口' }}</span><kbd v-if="!busy">Ctrl / ⌘ + Enter</kbd></div>
      </section>
    </div>
    <footer class="status-bar"><span>{{ loading ? '正在读取本地请求…' : '本地 HTTP 调试' }}</span><span>Ctrl / ⌘ + L 定位地址</span></footer>

    <aside v-if="sidebar" id="request-library" class="library" aria-label="请求历史与收藏">
      <div class="library-heading"><nav class="tabs" aria-label="请求记录分类"><button :aria-pressed="libraryTab === 'history'" @click="libraryTab = 'history'; deleteId = ''; confirmClear = false">历史 {{ history.length }}</button><button :aria-pressed="libraryTab === 'favorites'" @click="libraryTab = 'favorites'; deleteId = ''; confirmClear = false">收藏 {{ favorites.length }}</button></nav><button class="icon-button" aria-label="关闭历史与收藏" @click="closeLibrary"><HttpIcon name="close" /></button></div>
      <input ref="librarySearch" v-model="filter" class="library-search" aria-label="搜索请求记录" placeholder="搜索名称或 URL" />
      <div class="library-list"><p v-if="!list.length" class="quiet-state">{{ filter ? '没有匹配的请求' : libraryTab === 'history' ? '发送请求后，记录会保存在这里。' : '收藏常用请求，下次直接打开。' }}</p><article v-for="item in list" :key="item.id" class="saved-row"><button class="saved-request" :disabled="busy" @click="adopt(item.request, libraryTab === 'favorites' ? item.id : '')"><span class="saved-top"><b>{{ item.request.method }}</b><time>{{ timeLabel(item.time) }}</time><span v-if="item.status">{{ item.status }}</span></span><span class="saved-name" :title="item.name">{{ item.name }}</span><span v-if="libraryTab === 'favorites'" class="saved-url">{{ item.request.url }}</span></button><button class="icon-button remove-record" title="删除记录" aria-label="删除记录" @click="deleteId = item.id"><HttpIcon name="trash" /></button><div v-if="deleteId === item.id" class="delete-confirm"><span>删除这条记录？</span><button @click="removeItem(item.id)">删除</button><button @click="deleteId = ''">取消</button></div></article></div>
      <div v-if="libraryTab === 'history' && history.length" class="library-footer"><template v-if="confirmClear"><span>清空全部历史？</span><button @click="history = []; confirmClear = false; persist()">清空</button><button @click="confirmClear = false">取消</button></template><button v-else @click="confirmClear = true">清空历史</button><span v-if="!confirmClear">最近 100 条</span></div>
    </aside>
  </main>
</template>

<style>
button { border: 0; background: transparent; }
button:hover:not(:disabled) { background: var(--ui-hover); }
input, select, textarea { border: 1px solid var(--ui-control-line); border-radius: var(--ui-radius); background: var(--ui-surface); }
.http-tool { height: 100vh; display: flex; flex-direction: column; overflow: hidden; position: relative; border-top: 1px solid var(--ui-line); }
.request-bar { display: flex; align-items: stretch; gap: 0; padding: 10px 12px 6px; flex: none; }
.method { width: 94px; height: 38px; border-radius: var(--ui-radius) 0 0 var(--ui-radius); color: var(--ui-success); font: 600 12px var(--ui-mono); padding: 0 8px; background: var(--ui-surface-subtle); }
.url-input { flex: 1; min-width: 0; padding: 0 12px; height: 38px; border-radius: 0 var(--ui-radius) var(--ui-radius) 0; border-left: 0; font: 13px var(--ui-mono); }
.send-button { display: flex; align-items: center; justify-content: center; gap: 6px; width: 84px; margin-left: 8px; background: var(--ui-accent); color: var(--ui-on-accent); font-size: 13px; font-weight: 600; }
.send-button:focus-visible { outline-color: var(--ui-on-accent); outline-offset: -4px; }
.send-button:hover:not(:disabled), .small-primary:hover:not(:disabled) { background: var(--ui-accent-hover); }
.send-button:disabled { opacity: 1; background: var(--ui-surface-subtle); color: var(--ui-muted); }
.send-button.cancel { background: var(--ui-danger-soft); color: var(--ui-danger); }
.action-bar { display: flex; align-items: center; gap: 2px; padding: 0 10px 5px; min-height: 35px; flex: none; }
.action-bar button { display: flex; align-items: center; gap: 6px; height: 32px; padding: 0 7px; color: var(--ui-muted); white-space: nowrap; font-size: 12px; }
.action-bar button[aria-expanded=true] { background: var(--ui-accent-soft); color: var(--ui-accent); }
.spacer { flex: 1; }
.divider { width: 1px; height: 17px; background: var(--ui-line); margin: 0 4px; }
.icon-button { width: 32px; height: 32px; display: inline-flex; justify-content: center; align-items: center; padding: 6px; flex: none; color: var(--ui-muted); }
.save-bar { display: flex; gap: 8px; align-items: center; padding: 7px 12px; border-top: 1px solid var(--ui-line); }
.save-bar input { flex: 1; min-width: 0; height: 29px; padding: 4px 8px; }
.small-primary { background: var(--ui-accent); color: var(--ui-surface); padding: 7px 13px; }
.small-primary:focus-visible { outline-color: var(--ui-on-accent); outline-offset: -4px; }
.feedback { flex: none; display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 6px 12px; font-size: 12px; background: var(--ui-accent-soft); color: var(--ui-accent); }
.feedback.error { color: var(--ui-danger); background: var(--ui-danger-soft); }
.feedback span { overflow-wrap: anywhere; max-height: 64px; overflow: auto; }
.feedback .icon-button { height: 28px; color: inherit; }
.workbench { flex: 1; display: flex; flex-direction: column; min-height: 0; }
.request-section { flex: 0 0 43%; display: flex; flex-direction: column; min-height: 112px; border-top: 1px solid var(--ui-line); }
.tabs { display: flex; align-items: stretch; flex: none; }
.tabs button { border-radius: 0; padding: 8px 12px; font-size: 12px; color: var(--ui-muted); border-bottom: 2px solid transparent; white-space: nowrap; }
.tabs button[aria-pressed=true] { color: var(--ui-accent); border-bottom-color: var(--ui-accent); font-weight: 600; }
.count { margin-left: 5px; font-size: 11px; font-variant-numeric: tabular-nums; }
.request-content { flex: 1; min-height: 0; overflow: auto; }
.body-panel { height: 100%; min-height: 0; display: flex; flex-direction: column; }
.body-options { display: flex; align-items: center; gap: 12px; padding: 4px 12px; flex: none; }
.body-options select { font-size: 12px; padding: 3px 6px; }
.body-options button { font-size: 12px; padding: 5px; color: var(--ui-accent); }
.body-panel > .editor { flex: 1; min-height: 0; overflow: hidden; }
.scroll-area { overflow: auto; }
.quiet-state { color: var(--ui-muted); font-size: 12px; line-height: 1.7; margin: 0; padding: 18px 14px; }
.fields { padding: 10px 14px; display: flex; flex-direction: column; gap: 9px; }
.fields label { display: flex; align-items: center; gap: 12px; font-size: 12px; }
.fields label > input:not([type=checkbox]), .fields select { flex: 1; min-width: 0; max-width: 460px; height: 32px; padding: 4px 8px; }
.fields .check-field { gap: 6px; }
.field-note { margin: 0; font-size: 12px; line-height: 1.6; color: var(--ui-muted); }
.response-section { flex: 1; display: flex; flex-direction: column; min-height: 115px; border-top: 1px solid var(--ui-line); }
.response-heading { display: flex; align-items: center; flex-wrap: wrap; gap: 12px; min-height: 36px; padding: 7px 12px; background: var(--ui-surface-subtle); flex: none; font-size: 12px; color: var(--ui-muted); font-variant-numeric: tabular-nums; }
.response-heading strong { font-size: 12px; font-weight: 600; color: var(--ui-text); }
.status { color: var(--ui-success); font-weight: 600; }
.status.bad { color: var(--ui-danger); }
.stale { margin-left: auto; color: var(--ui-warning); }
.loading-label { color: var(--ui-accent); }
.response-tools { display: flex; align-items: center; padding-right: 8px; border-bottom: 1px solid var(--ui-line); flex: none; gap: 3px; }
.response-tools > button { font-size: 12px; min-height: 30px; color: var(--ui-muted); padding: 5px 7px; }
.response-tools > button[aria-pressed=true] { color: var(--ui-accent); background: var(--ui-accent-soft); }
.response-code { flex: 1; min-height: 0; overflow: hidden; }
.response-empty { flex: 1; min-height: 0; display: flex; flex-direction: column; justify-content: center; align-items: center; color: var(--ui-muted); padding: 14px; }
.response-empty > svg { width: 27px; height: 27px; color: var(--ui-muted); }
.response-empty p { margin: 10px 0 5px; font-size: 13px; color: var(--ui-text); }
.response-empty span { font-size: 12px; }
.response-empty kbd { margin-top: 12px; padding: 3px 7px; border: 1px solid var(--ui-line); border-radius: var(--ui-radius-sm); background: var(--ui-surface-subtle); font: 11px var(--ui-font); }
.response-headers { overflow: auto; padding: 0 14px; min-height: 0; }
.response-headers dl { display: grid; grid-template-columns: minmax(100px, 1fr) minmax(180px, 2fr); font: 12px/1.65 var(--ui-mono); margin: 0; }
.response-headers dt, .response-headers dd { padding: 7px 0; border-bottom: 1px solid var(--ui-line); margin: 0; overflow-wrap: anywhere; }
.response-headers dd { padding-left: 14px; }
.final-url { color: var(--ui-muted); font-size: 11px; overflow-wrap: anywhere; }
.limit-notice { padding: 4px 12px; color: var(--ui-warning); background: var(--ui-warning-soft); font-size: 11px; }
.status-bar { display: flex; align-items: center; justify-content: space-between; gap: 10px; height: 32px; padding: 5px 12px; font-size: 12px; color: var(--ui-muted); background: var(--ui-canvas); border-top: 1px solid var(--ui-line); flex: none; }
.import-view { flex: 1; min-height: 0; display: flex; flex-direction: column; padding: 14px; gap: 10px; border-top: 1px solid var(--ui-line); }
.section-heading { display: flex; align-items: center; justify-content: space-between; }
.section-heading strong { font-size: 14px; font-weight: 600; }
.import-view p { margin: 0; font-size: 12px; color: var(--ui-muted); }
.import-view textarea { flex: 1; min-height: 70px; resize: none; padding: 12px; font: 13px/1.65 var(--ui-mono); }
.import-view .import-error { color: var(--ui-danger); }
.import-footer { display: flex; align-items: center; justify-content: space-between; gap: 8px; font-size: 11px; color: var(--ui-muted); }
.library { position: absolute; top: 0; bottom: 32px; left: 0; width: min(340px, 85%); display: flex; flex-direction: column; background: var(--ui-surface); box-shadow: var(--ui-shadow-menu); z-index: 5; }
.library-heading { display: flex; justify-content: space-between; align-items: center; padding-right: 6px; border-bottom: 1px solid var(--ui-line); }
.library-search { margin: 10px; padding: 7px 9px; flex: none; }
.library-list { overflow: auto; flex: 1; min-height: 0; }
.saved-row { position: relative; border-bottom: 1px solid var(--ui-line); }
.saved-request { text-align: left; display: block; width: 100%; padding: 10px 34px 10px 12px; border-radius: 0; }
.saved-top { display: flex; align-items: center; gap: 10px; color: var(--ui-muted); font-size: 12px; font-variant-numeric: tabular-nums; }
.saved-top b { color: var(--ui-success); font: bold 11px var(--ui-mono); }
.saved-top time { flex: 1; }
.saved-name { display: block; margin-top: 5px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-size: 12px; }
.saved-url { display: block; font: 12px var(--ui-mono); color: var(--ui-muted); margin-top: 4px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.remove-record { position: absolute; top: 24px; right: 4px; }
.delete-confirm, .library-footer { display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 9px 12px; font-size: 11px; color: var(--ui-muted); }
.delete-confirm { background: var(--ui-danger-soft); color: var(--ui-danger); }
.library-footer { border-top: 1px solid var(--ui-line); }
@media (max-height: 440px) { .response-empty > svg, .response-empty kbd { display: none; } .response-empty { padding: 8px; } .request-section { flex-basis: 44%; } }
@media (max-width: 620px) { .request-bar { padding: 8px 8px 5px; } .action-bar { padding-left: 5px; padding-right: 5px; } .action-bar button { padding-left: 5px; padding-right: 5px; } .tabs button { padding-left: 9px; padding-right: 9px; } .response-heading { gap: 8px; } }
</style>
