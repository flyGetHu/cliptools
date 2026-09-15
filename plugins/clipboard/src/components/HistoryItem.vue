<script setup lang="ts">
import { computed } from "vue";
import { convertFileSrc } from "@tauri-apps/api/core";
import { KIND, type ClipboardEntry } from "../api/clipboard";

const props = defineProps<{
  entry: ClipboardEntry;
  selected: boolean;
  copied: boolean;
}>();

defineEmits<{ select: []; paste: []; togglePin: [] }>();

const kindLabel = computed(() => {
  switch (props.entry.kind) {
    case KIND.TEXT:
      return "文本";
    case KIND.RICH_TEXT:
      return "富文本";
    case KIND.IMAGE:
      return "图片";
    case KIND.FILES:
      return "文件";
    default:
      return "未知";
  }
});

const preview = computed(() => {
  const entry = props.entry;
  if (entry.kind === KIND.FILES) {
    return (entry.files ?? []).join("\n");
  }
  if (entry.kind === KIND.IMAGE) {
    return "";
  }
  return entry.text ?? "";
});

const imageSrc = computed(() =>
  entryIsImage() && props.entry.blobPath ? convertFileSrc(props.entry.blobPath) : "",
);

function entryIsImage(): boolean {
  return props.entry.kind === KIND.IMAGE;
}

function relativeTime(ms: number): string {
  const diff = Date.now() - ms;
  if (diff < 60_000) return "刚刚";
  if (diff < 3_600_000) return `${Math.floor(diff / 60_000)} 分钟前`;
  if (diff < 86_400_000) return `${Math.floor(diff / 3_600_000)} 小时前`;
  return new Date(ms).toLocaleString();
}
</script>

<template>
  <div
    class="item"
    :class="{ selected: selected, copied: copied }"
    role="option"
    :aria-selected="selected"
    title="单击复制 · 双击粘贴到原应用"
    @click="$emit('select')"
    @dblclick="$emit('paste')"
  >
    <div class="row-main">
      <img
        v-if="imageSrc"
        :src="imageSrc"
        class="thumb"
        loading="lazy"
        decoding="async"
        alt="剪贴板图片"
      />
      <p v-else class="preview">{{ preview }}</p>
    </div>
    <div class="meta">
      <button
        class="pin-btn"
        :class="{ pinned: entry.pinned }"
        :aria-pressed="entry.pinned"
        :title="entry.pinned ? '取消收藏' : '收藏'"
        :aria-label="entry.pinned ? '取消收藏' : '收藏'"
        @click.stop="$emit('togglePin')"
      >
        <svg viewBox="0 0 24 24" aria-hidden="true">
          <path
            d="M12 2.5l2.9 6 6.6.9-4.8 4.6 1.2 6.5L12 17.4l-5.9 3.1 1.2-6.5L2.5 9.4l6.6-.9z"
          />
        </svg>
      </button>
      <span class="kind-tag">{{ kindLabel }}</span>
      <span v-if="entry.kind === KIND.FILES && entry.files" class="count"
        >{{ entry.files.length }} 项</span
      >
      <span class="spacer" />
      <span v-if="copied" class="copied-flag">已复制</span>
      <span class="time">{{ relativeTime(entry.createdAt) }}</span>
    </div>
  </div>
</template>

<style scoped>
.item {
  padding: 8px 10px;
  border-radius: 8px;
  cursor: pointer;
  border: 1px solid transparent;
}

.item:hover {
  background: #23262c;
}

/* 选中态必须在 hover 之后声明,同优先级下保证鼠标悬停选中行时不被 hover 样式覆盖 */
.item.selected {
  background: #2c3140;
  border-color: #3d6ea5;
  box-shadow: inset 3px 0 0 0 #3d6ea5;
}

.item.copied {
  border-color: #3f9e64;
}

.row-main {
  min-height: 20px;
}

.preview {
  margin: 0;
  font-size: 14px;
  line-height: 1.5;
  color: #d7dae0;
  white-space: pre-wrap;
  word-break: break-all;
  display: -webkit-box;
  -webkit-line-clamp: 2;
  -webkit-box-orient: vertical;
  overflow: hidden;
}

.thumb {
  max-width: 100%;
  max-height: 120px;
  border-radius: 6px;
  object-fit: contain;
}

.meta {
  margin-top: 4px;
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12px;
  color: #8b919c;
}

.kind-tag {
  padding: 0 6px;
  border-radius: 4px;
  background: #333842;
  color: #9fb3c8;
}

.pin-btn {
  display: inline-flex;
  align-items: center;
  padding: 2px;
  border: none;
  background: none;
  color: #8b919c;
  cursor: pointer;
}

.pin-btn:hover {
  color: #d7dae0;
}

.pin-btn.pinned {
  color: #e2b93b;
}

.pin-btn.pinned:hover {
  color: #e2b93b;
}

.pin-btn svg {
  width: 14px;
  height: 14px;
  display: block;
}

.pin-btn path {
  fill: none;
  stroke: currentColor;
  stroke-width: 1.6;
  stroke-linejoin: round;
}

.pin-btn.pinned path {
  fill: currentColor;
}

.copied-flag {
  color: #55b381;
}

.spacer {
  flex: 1;
}
</style>
