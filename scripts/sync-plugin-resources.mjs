// 构建前把各插件的 plugin.json 与 dist 产物同步到 src-tauri/plugins/,
// 供 tauri.conf.json 的 bundle.resources 以无 ../ 的相对路径打进安装包
// (tauri 对 ../ 源路径会落地为字面 _up_ 目录,2026-09-15 实测踩坑)。
import { cpSync, mkdirSync, readdirSync, rmSync, existsSync } from "node:fs";
import { join, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const root = dirname(dirname(fileURLToPath(import.meta.url)));
const src = join(root, "plugins");
const dest = join(root, "src-tauri", "plugins");

rmSync(dest, { recursive: true, force: true });
if (!existsSync(src)) {
  console.log("plugins/ not found, skip sync");
  process.exit(0);
}
for (const name of readdirSync(src, { withFileTypes: true })) {
  if (!name.isDirectory()) continue;
  const pluginDir = join(src, name.name);
  const manifest = join(pluginDir, "plugin.json");
  const dist = join(pluginDir, "dist");
  const target = join(dest, name.name);
  if (existsSync(manifest)) {
    mkdirSync(target, { recursive: true });
    cpSync(manifest, join(target, "plugin.json"));
  }
  if (existsSync(dist)) {
    mkdirSync(target, { recursive: true });
    cpSync(dist, join(target, "dist"), { recursive: true });
  }
  console.log(`synced plugin ${name.name}`);
}
