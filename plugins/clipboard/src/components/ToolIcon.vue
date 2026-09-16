<script setup lang="ts">
defineProps<{ name: string }>();
const paths: Record<string, string> = {
  all: "M9 5H6a2 2 0 0 0-2 2v13h12V7a2 2 0 0 0-2-2h-1M8 3h6v4H8zM16 12a5 5 0 1 1 0 10 5 5 0 0 1 0-10M16 14v3l2 1",
  text: "M4 5h16M12 5v15M8 20h8M4 5v3M20 5v3",
  image: "M3 3h18v18H3zM3 16l5-5 4 4 3-3 6 6M16 7h.01",
  file: "M14 3H5v18h14V8zM14 3v5h5M9 12h6M9 16h6",
  star: "m12 3 2.8 5.7 6.3.9-4.5 4.4 1 6.2-5.6-2.9-5.6 2.9 1-6.2L2.9 9.6l6.3-.9z",
  copy: "M9 8h12v13H9zM15 8V3H3v13h6",
  paste: "m3 3 18 9-18 9 4-9zM7 12h14",
  expand: "M14 3h7v7M21 3l-9 9M10 3H3v18h18v-7",
  trash: "M3 6h18M9 6V3h6v3M5 6l1 15h12l1-15M10 10v7M14 10v7",
  broom: "M15 3 9 13M7 12l10 5-3 5-11-6zM7 17l-2 3M10 19l-1 2",
  close: "m6 6 12 12M6 18 18 6",
  back: "m10 5-7 7 7 7M3 12h18",
  settings: "M4 7h4m4 0h8M4 17h8m4 0h4M8 4h4v6H8zM12 14h4v6h-4z",
};
</script>
<template>
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7"
    stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
    <path :d="paths[name] || paths.file" />
  </svg>
</template>
<style scoped>svg { width: 20px; height: 20px; flex: none; }</style>
