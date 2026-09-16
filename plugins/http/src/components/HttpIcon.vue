<script setup lang="ts">
defineProps<{ name: string }>();
const paths: Record<string, string> = {
  history: "M3 11a9 9 0 1 1 3 8M3 4v7h7M12 7v5l3 2",
  star: "m12 3 2.8 5.7 6.3.9-4.5 4.4 1 6.2-5.6-2.9-5.6 2.9 1-6.2L2.9 9.6l6.3-.9z",
  copy: "M9 8h12v13H9zM15 8V3H3v13h6",
  plus: "M12 4v16M4 12h16", close: "m6 6 12 12M6 18 18 6",
  trash: "M3 6h18M9 6V3h6v3M5 6l1 15h12l1-15M10 10v7M14 10v7",
  send: "m8 4 12 8-12 8z", stop: "M5 5h14v14H5z",
  code: "m8 6-6 6 6 6M16 6l6 6-6 6M14 3l-4 18",
  paste: "M9 4H5v17h14V4h-4M9 2h6v5H9zM8 12h8M8 16h5",
  arrow: "M5 12h14m-6-6 6 6-6 6",
};
</script>
<template><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path :d="paths[name] || paths.code" /></svg></template>
<style scoped>svg { width: 17px; height: 17px; flex: none; }</style>
