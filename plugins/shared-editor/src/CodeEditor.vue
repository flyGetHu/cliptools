<script setup lang="ts">
import { onMounted, onUnmounted, ref, watch } from "vue";
import { Compartment, EditorState } from "@codemirror/state";
import { EditorView, keymap, lineNumbers, drawSelection, highlightActiveLine, highlightActiveLineGutter, placeholder } from "@codemirror/view";
import { defaultKeymap, history, historyKeymap, indentWithTab } from "@codemirror/commands";
import { bracketMatching, foldGutter, foldKeymap, foldAll, unfoldAll, syntaxHighlighting, HighlightStyle, indentUnit, indentOnInput } from "@codemirror/language";
import { json, jsonParseLinter } from "@codemirror/lang-json";
import { search, searchKeymap, highlightSelectionMatches, searchPanelOpen, closeSearchPanel } from "@codemirror/search";
import { closeBrackets, closeBracketsKeymap } from "@codemirror/autocomplete";
import { linter } from "@codemirror/lint";
import { tags } from "@lezer/highlight";

const props = withDefaults(defineProps<{
  modelValue: string; readonly: boolean; wrap: boolean;
  language?: "json" | "text"; label?: string; hint?: string; compact?: boolean;
}>(), { language: "json", label: "JSON 内容", hint: "粘贴 JSON，自动格式化", compact: false });
const emit = defineEmits<{
  "update:modelValue": [value: string]; edit: []; paste: []; format: []; escape: [];
}>();
const parent = ref<HTMLDivElement | null>(null);
const wrapping = new Compartment();
const editable = new Compartment();
const language = new Compartment();
let view: EditorView | undefined;
let applying = false;
const colors = HighlightStyle.define([
  { tag: tags.propertyName, color: "var(--ui-code-key)" },
  { tag: tags.string, color: "var(--ui-code-string)" },
  { tag: tags.number, color: "var(--ui-success)" },
  { tag: [tags.bool, tags.null], color: "var(--ui-code-literal)" },
  { tag: [tags.bracket, tags.punctuation], color: "var(--ui-text)" },
]);
const theme = EditorView.theme({
  "&": { height: "100%", color: "var(--ui-text)", backgroundColor: "var(--ui-surface)", fontSize: "15px" },
  "&.cm-focused": { outline: "none" },
  ".cm-scroller": { overflow: "auto", fontFamily: "var(--ui-mono)", lineHeight: "1.65" },
  ".cm-content": { padding: "10px 0", caretColor: "var(--ui-accent)", minHeight: "100%" },
  ".cm-line": { padding: "0 16px 0 8px" },
  ".cm-gutters": { backgroundColor: "var(--ui-surface)", border: "none", color: "var(--ui-muted)" },
  ".cm-lineNumbers .cm-gutterElement": { minWidth: "38px", padding: "0 5px 0 8px" },
  ".cm-foldGutter .cm-gutterElement": { padding: "0 7px", display: "flex", alignItems: "center", justifyContent: "center" },
  ".cm-activeLine, .cm-activeLineGutter": { backgroundColor: "var(--ui-surface-subtle)" },
  "&.cm-focused .cm-activeLineGutter": { color: "var(--ui-accent)" },
  ".cm-cursor": { borderLeftColor: "var(--ui-text)", borderLeftWidth: "2px" },
  "&.cm-focused .cm-selectionBackground, .cm-selectionBackground, ::selection": { backgroundColor: "var(--ui-selection)" },
  ".cm-matchingBracket": { outline: "1px solid var(--ui-success)", backgroundColor: "var(--ui-success-soft)" },
  ".cm-foldPlaceholder": { backgroundColor: "var(--ui-surface-subtle)", border: "1px solid var(--ui-line)", color: "var(--ui-muted)", borderRadius: "3px", padding: "0 4px" },
  ".cm-placeholder": { color: "var(--ui-muted)" },
  ".cm-panels": { backgroundColor: "var(--ui-canvas)", color: "var(--ui-text)", fontFamily: "var(--ui-font)", fontSize: "12px" },
  ".cm-textfield": { background: "var(--ui-surface)", color: "var(--ui-text)", border: "1px solid var(--ui-control-line)", borderRadius: "3px" },
  ".cm-button": { background: "var(--ui-surface)", color: "var(--ui-text)", border: "1px solid var(--ui-control-line)", borderRadius: "3px" },
});
function replace(value: string): void {
  if (!view || view.state.doc.toString() === value) return;
  applying = true;
  view.dispatch({ changes: { from: 0, to: view.state.doc.length, insert: value }, selection: { anchor: 0 } });
  applying = false;
}
onMounted(() => {
  const lint = jsonParseLinter();
  view = new EditorView({
    parent: parent.value!,
    state: EditorState.create({
      doc: props.modelValue,
      extensions: [
        language.of(props.language === "json" ? [json(), linter(editor => editor.state.doc.length && !props.readonly ? lint(editor) : [], { delay: 600 })] : []),
        lineNumbers(), foldGutter({ markerDOM: open => {
          const marker = document.createElement("span");
          marker.className = open ? "fold-arrow open" : "fold-arrow";
          marker.title = open ? "折叠" : "展开";
          return marker;
        }}),
        history(), drawSelection(), highlightActiveLine(), highlightActiveLineGutter(),
        indentUnit.of("    "), indentOnInput(), bracketMatching(), closeBrackets(),
        syntaxHighlighting(colors), theme, highlightSelectionMatches(),
        search({ top: true }),
        placeholder(props.hint),
        ...(props.compact ? [EditorView.theme({ "&": { fontSize: "13px" }, ".cm-content": { padding: "6px 0" } })] : []),
        EditorView.contentAttributes.of({ "aria-label": props.label, "aria-description": "Tab 缩进；Windows 按 Ctrl+M、macOS 按 Shift+Alt+M 后可用 Tab 移出编辑器。", spellcheck: "false" }),
        wrapping.of(props.wrap ? EditorView.lineWrapping : []),
        editable.of(EditorState.readOnly.of(props.readonly)),
        EditorState.phrases.of({ "Find": "查找", "Replace": "替换", "next": "下一个", "previous": "上一个", "all": "全部", "replace": "替换", "replace all": "全部替换", "close": "关闭", "match case": "区分大小写", "regexp": "正则表达式", "by word": "整词" }),
        keymap.of([
          { key: "Mod-Enter", run: () => { emit("format"); return true; } },
          { key: "Escape", run: editor => {
            if (searchPanelOpen(editor.state)) return closeSearchPanel(editor);
            emit("escape"); return true;
          }},
          ...closeBracketsKeymap, ...defaultKeymap, ...historyKeymap, ...searchKeymap, ...foldKeymap, indentWithTab,
        ]),
        EditorView.updateListener.of(update => {
          if (!update.docChanged) return;
          emit("update:modelValue", update.state.doc.toString());
          if (!applying) {
            emit("edit");
            if (update.transactions.some(transaction => transaction.isUserEvent("input.paste"))
              && (update.startState.doc.length === 0 || update.startState.selection.main.to - update.startState.selection.main.from === update.startState.doc.length)) emit("paste");
          }
        }),
      ],
    }),
  });
});
watch(() => props.modelValue, replace);
watch(() => props.readonly, value => view?.dispatch({ effects: editable.reconfigure(EditorState.readOnly.of(value)) }));
watch(() => props.wrap, value => view?.dispatch({ effects: wrapping.reconfigure(value ? EditorView.lineWrapping : []) }));
watch(() => props.language, value => view?.dispatch({ effects: language.reconfigure(value === "json" ? [json(), linter(editor => editor.state.doc.length && !props.readonly ? jsonParseLinter()(editor) : [], { delay: 600 })] : []) }));
onUnmounted(() => view?.destroy());
defineExpose({
  focus: () => view?.focus(),
  fold: () => { if (view) foldAll(view); },
  unfold: () => { if (view) unfoldAll(view); },
});
</script>
<template><div ref="parent" class="editor" /></template>
<style>
.editor { height: 100%; min-height: 0; }
.fold-arrow { display: block; width: 8px; height: 8px; border-right: 1px solid var(--ui-text); border-bottom: 1px solid var(--ui-text); transform: rotate(-45deg); margin-right: 2px; }
.fold-arrow.open { transform: rotate(45deg); margin-top: -4px; }
</style>
