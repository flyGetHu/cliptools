<script setup lang="ts">
import { computed, ref } from "vue";
import { KIND, imageUrl, type ClipboardEntry } from "../api/clipboard";
import ToolIcon from "./ToolIcon.vue";
import type { PasteGesture } from "../api/settings";
const props = defineProps<{ entry: ClipboardEntry; selected: boolean; copied: boolean; index: number; now: number; query: string; pasteGesture: PasteGesture | null }>();
const emit = defineEmits<{ select: []; paste: []; menu: [event: MouseEvent] }>();
function onClick(event: MouseEvent): void {
  // A double click also dispatches two clicks. Only its first click may paste in single-click mode.
  if (props.pasteGesture === "singleClick") {
    if (event.detail <= 1) emit("paste");
  } else emit("select");
}
const brokenImage = ref(false);
const preview = computed(() => props.entry.text || (props.entry.kind === KIND.RICH_TEXT ? "富文本内容 · 查看详情" : ""));
function highlight(text: string): { text: string; match: boolean }[] {
  const query = props.query.trim();
  if (!query) return [{ text, match: false }];
  const pattern = new RegExp(query.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"), "giu");
  const parts: { text: string; match: boolean }[] = [];
  let position = 0;
  for (const match of text.matchAll(pattern)) {
    parts.push({ text: text.slice(position, match.index), match: false }, { text: match[0], match: true });
    position = match.index! + match[0].length;
  }
  parts.push({ text: text.slice(position), match: false });
  return parts;
}
const previewParts = computed(() => highlight(preview.value));
const relativeTime = computed(() => {
  const elapsed = Math.max(0, props.now - props.entry.createdAt);
  if (elapsed < 60_000) return "刚刚";
  if (elapsed < 3_600_000) return `${Math.floor(elapsed / 60_000)} 分钟前`;
  if (elapsed < 86_400_000) return `${Math.floor(elapsed / 3_600_000)} 小时前`;
  if (elapsed < 604_800_000) return `${Math.floor(elapsed / 86_400_000)} 天前`;
  return new Date(props.entry.createdAt).toLocaleDateString();
});
function fileName(path: string): string { return path.split(/[\\/]/).filter(Boolean).pop() || path; }
</script>
<template>
  <div :id="'entry-' + entry.id" class="item" :class="{ selected }" role="option" :aria-selected="selected"
    tabindex="-1" :title="pasteGesture === 'singleClick' ? '单击粘贴 · 右键预览或更多操作' : '单击选中 · 双击粘贴 · 右键更多操作'"
    @click="onClick" @dblclick="pasteGesture === 'doubleClick' && $emit('paste')" @contextmenu.prevent="$emit('menu', $event)">
    <div v-if="entry.kind === KIND.IMAGE" class="image-preview">
      <img v-if="entry.blobPath && !brokenImage" :src="imageUrl(entry.blobPath)" alt="剪贴板图片预览"
        loading="lazy" @error="brokenImage = true" />
      <span v-else class="image-missing"><ToolIcon name="image" /> 图片副本不可用</span>
    </div>
    <div v-else-if="entry.kind === KIND.FILES" class="files">
      <div v-for="path in (entry.files || []).slice(0, selected ? 5 : 2)" :key="path" class="file-row">
        <ToolIcon name="file" /><div><strong>{{ fileName(path) }}</strong><span><template v-for="(part, i) in highlight(path)" :key="i"><mark v-if="part.match">{{ part.text }}</mark><template v-else>{{ part.text }}</template></template></span></div>
      </div>
      <span v-if="(entry.files?.length || 0) > (selected ? 5 : 2)" class="more-files">还有更多文件，查看详情显示全部</span>
    </div>
    <p v-else class="preview"><template v-for="(part, i) in previewParts" :key="i"><mark v-if="part.match">{{ part.text }}</mark><template v-else>{{ part.text }}</template></template></p>
    <div class="meta">
      <ToolIcon v-if="entry.pinned" name="star" class="pinned" />
      <time :datetime="new Date(entry.createdAt).toISOString()" :title="new Date(entry.createdAt).toLocaleString()">{{ relativeTime }}</time>
      <span v-if="entry.kind === KIND.RICH_TEXT" class="format">富文本</span>
      <span class="spacer" />
      <span v-if="copied" class="copied">已复制</span>
      <span v-if="entry.kind === KIND.IMAGE">图像</span>
      <span v-else-if="entry.kind === KIND.FILES">{{ entry.files?.length || 0 }} 个文件</span>
      <span v-else-if="entry.textLength != null">{{ entry.textLength.toLocaleString() }} 字符</span>
      <span class="index">{{ index + 1 }}</span>
    </div>
  </div>
</template>
<style scoped>
mark { color: inherit; background: var(--ui-highlight); border-radius: 2px; }
.item { padding: 14px 18px 10px; border-bottom: 1px solid var(--ui-line); position: relative; cursor: default; flex: none; }
.item:hover { background: var(--ui-surface-subtle); }
.item.selected { background: var(--ui-accent-soft); outline: 1px solid var(--ui-accent); outline-offset: -1px; border-radius: var(--ui-radius-sm); }
.item:focus-visible { background: var(--ui-accent-soft); }
.preview { margin: 0 0 8px; white-space: pre-wrap; overflow-wrap: anywhere; font-size: 15px; line-height: 1.65; display: -webkit-box; -webkit-box-orient: vertical; -webkit-line-clamp: 3; overflow: hidden; }
.selected .preview { -webkit-line-clamp: 7; }
.meta { display: flex; align-items: center; gap: 10px; min-height: 20px; color: var(--ui-muted); font-size: 12px; font-variant-numeric: tabular-nums; }
.spacer { flex: 1; }
.index { width: 22px; text-align: right; }
.pinned { width: 13px; height: 13px; color: var(--ui-accent); fill: var(--ui-accent); }
.copied { color: var(--ui-success); }
.image-preview { margin-bottom: 8px; }
.image-preview img { display: block; max-width: 100%; max-height: 140px; object-fit: contain; object-position: left; }
.selected .image-preview img { max-height: 220px; }
.image-missing { display: flex; align-items: center; gap: 8px; padding: 18px 0; color: var(--ui-muted); }
.file-row { display: flex; align-items: flex-start; gap: 10px; padding: 5px 0; }
.file-row > svg { margin-top: 3px; color: var(--ui-muted); }
.file-row > div { min-width: 0; }
.file-row strong { display: block; font-size: 15px; font-weight: 500; overflow-wrap: anywhere; }
.file-row span { display: block; color: var(--ui-muted); font-size: 12px; overflow-wrap: anywhere; margin-top: 4px; }
.files { margin-bottom: 8px; }
.more-files { color: var(--ui-muted); font-size: 12px; }
@media (max-width: 600px) { .item { padding-left: 14px; padding-right: 14px; } .preview { font-size: 15px; } }
</style>
