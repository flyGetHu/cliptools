<script setup lang="ts">
import type { Pair } from "../model";
import { pair } from "../model";
import HttpIcon from "./HttpIcon.vue";
const props = defineProps<{ modelValue: Pair[]; label: string }>();
const emit = defineEmits<{ "update:modelValue": [rows: Pair[]] }>();
function update(index: number, key: keyof Pair, value: string | boolean): void {
  emit("update:modelValue", props.modelValue.map((row, i) => i === index ? { ...row, [key]: value } : row));
}
function add(): void { emit("update:modelValue", [...props.modelValue, pair()]); }
</script>
<template>
  <div class="pair-editor">
    <div class="pair-labels"><span></span><span>名称</span><span>值</span><span></span></div>
    <div v-for="(row, index) in modelValue" :key="index" class="pair-row" :class="{ muted: !row.enabled }">
      <input type="checkbox" :checked="row.enabled" :aria-label="`启用${label}第 ${index + 1} 项`" @change="update(index, 'enabled', ($event.target as HTMLInputElement).checked)" />
      <input :value="row.name" :aria-label="`${label}名称 ${index + 1}`" placeholder="名称" spellcheck="false" @input="update(index, 'name', ($event.target as HTMLInputElement).value)" />
      <input :value="row.value" :aria-label="`${label}值 ${index + 1}`" placeholder="值" spellcheck="false" @input="update(index, 'value', ($event.target as HTMLInputElement).value)" />
      <button class="icon-button" :aria-label="`删除${label}第 ${index + 1} 项`" title="删除此项" @click="emit('update:modelValue', modelValue.filter((_, i) => i !== index))"><HttpIcon name="close" /></button>
    </div>
    <button class="add-row" @click="add"><HttpIcon name="plus" />添加{{ label }}</button>
  </div>
</template>
<style scoped>
.pair-labels, .pair-row { display: grid; grid-template-columns: 28px minmax(100px, 1fr) minmax(120px, 1.5fr) 30px; align-items: center; gap: 4px; }
.pair-labels { padding: 7px 8px; color: var(--ui-muted); font-size: 12px; background: var(--ui-surface-subtle); }
.pair-row { padding: 3px 8px; border-top: 1px solid var(--ui-line); }
.pair-row:focus-within { background: var(--ui-surface-subtle); }
.pair-row input:not([type=checkbox]) { width: 100%; border: 0; height: 32px; background: transparent; font: 13px var(--ui-mono); padding: 5px; }
.pair-row input[type=checkbox] { justify-self: center; }
.pair-row.muted input:not([type=checkbox]) { color: var(--ui-muted); }
.add-row { display: flex; align-items: center; gap: 5px; min-height: 32px; margin: 4px 0 4px 32px; padding: 5px; border: 0; color: var(--ui-accent); background: transparent; font-size: 12px; }
</style>
