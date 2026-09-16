<script setup lang="ts">
import { onMounted, ref } from "vue";
import { getPasteGesture, setPasteGesture, type PasteGesture } from "../api/settings";

const gesture = defineModel<PasteGesture | null>({ required: true });
const emit = defineEmits<{ loadError: [] }>();
const draft = ref<PasteGesture>("doubleClick");
const busy = ref(false);
const error = ref("");
const status = ref("");

async function load(): Promise<void> {
  busy.value = true;
  error.value = "";
  try { gesture.value = draft.value = await getPasteGesture(); }
  catch (err) {
    error.value = "读取粘贴设置失败：" + String(err);
    emit("loadError");
  } finally { busy.value = false; }
}
async function save(): Promise<void> {
  if (busy.value || !gesture.value || draft.value === gesture.value) return;
  busy.value = true;
  error.value = "";
  status.value = "";
  try {
    await setPasteGesture(draft.value);
    gesture.value = draft.value;
    status.value = "已保存，重启后仍然生效。";
  } catch (err) {
    draft.value = gesture.value;
    error.value = "保存失败，已保留原设置：" + String(err);
  } finally { busy.value = false; }
}
onMounted(load);
</script>

<template>
  <section id="paste-settings" class="paste-settings" aria-label="剪贴板设置" :aria-busy="busy">
    <fieldset :disabled="busy || gesture === null">
      <legend>粘贴方式</legend>
      <div class="options">
        <label><input v-model="draft" type="radio" name="paste-gesture" value="doubleClick" @change="save" />双击粘贴<span>单击仅选中</span></label>
        <label><input v-model="draft" type="radio" name="paste-gesture" value="singleClick" @change="save" />单击粘贴<span>点击即粘贴并收起</span></label>
      </div>
    </fieldset>
    <p class="help">右键可预览、复制或管理记录；两种方式都支持 Enter 粘贴。</p>
    <p v-if="error" class="save-error" role="alert">{{ error }} <button v-if="gesture === null" :disabled="busy" @click="load">重新读取</button></p>
    <p v-else class="save-status" role="status">{{ busy ? (gesture === null ? '正在读取…' : '正在保存…') : status || '更改后自动保存。' }}</p>
  </section>
</template>

<style scoped>
.paste-settings { flex: 1; min-height: 0; overflow: auto; margin: 0 8px 8px; padding: 20px 18px; background: var(--ui-surface); border: 1px solid var(--ui-line); border-radius: var(--ui-radius); }
fieldset { margin: 0; padding: 0; border: 0; min-width: 0; }
legend { padding: 0; margin-bottom: 12px; font-size: 14px; font-weight: 600; }
.options { display: flex; flex-wrap: wrap; gap: 12px 28px; }
label { display: grid; grid-template-columns: 18px auto; gap: 4px 8px; align-items: center; cursor: pointer; font-size: 14px; }
input { margin: 0; width: 16px; height: 16px; accent-color: var(--ui-accent); }
label span { grid-column: 2; font-size: 12px; color: var(--ui-muted); }
fieldset:disabled label { cursor: default; opacity: .6; }
.help, .save-status, .save-error { margin: 10px 0 0; font-size: 12px; line-height: 1.6; color: var(--ui-muted); }
.save-status { color: var(--ui-success); }
.save-error { color: var(--ui-danger); overflow-wrap: anywhere; }
.save-error button { padding: 2px 8px; border: 1px solid var(--ui-control-line); border-radius: 4px; color: var(--ui-text); background: var(--ui-surface); }
</style>
