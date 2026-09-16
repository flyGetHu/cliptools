<script setup lang="ts">
defineProps<{ name: string }>();
const paths: Record<string, string> = {
  format: "M9 3H6v6c0 2-1 3-3 3 2 0 3 1 3 3v6h3M15 3h3v6c0 2 1 3 3 3-2 0-3 1-3 3v6h-3",
  fold: "m7 4 5 5 5-5M7 20l5-5 5 5",
  unfold: "m7 9 5-5 5 5M7 15l5 5 5-5",
  wrap: "M3 5h18M3 10h14a4 4 0 0 1 0 8h-5M3 15h4M3 20h4m8-5-3 3 3 3",
  compress: "M3 10h18M3 14h18M12 2v5m-3-3 3 3 3-3M12 22v-5m-3 3 3-3 3 3",
  quote: "M5 7h5v6H7c0 2-1 4-3 5M14 7h5v6h-3c0 2-1 4-3 5",
  code: "m8 5-6 7 6 7M16 5l6 7-6 7",
  copy: "M7 3h9l4 4v14H7zM16 3v5h4M11 12h5M11 16h5M3 7v14",
  more: "M5 12h.01M12 12h.01M19 12h.01",
  close: "m6 6 12 12M6 18 18 6",
  back: "m10 5-7 7 7 7M3 12h18",
};
</script>
<template><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path :d="paths[name]" /></svg></template>
<style scoped>svg { width: 21px; height: 21px; flex: none; }</style>
