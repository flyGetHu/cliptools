import { cpSync, mkdirSync, rmSync, existsSync, realpathSync } from "node:fs";
import { join, sep } from "node:path";
import { builtinPlugins, root } from "./builtin-plugins.mjs";

const plugins = builtinPlugins();
for (const plugin of plugins) {
  if (!existsSync(join(plugin.path, plugin.manifest.main))) {
    throw new Error(plugin.id + " 缺少入口产物，请先构建内置插件");
  }
}
const workspace = realpathSync(root);
const destination = join(workspace, "src-tauri", "plugins");
if (existsSync(destination) && !realpathSync(destination).startsWith(workspace + sep)) {
  throw new Error("插件资源输出目录越界");
}
rmSync(destination, { recursive: true, force: true });
for (const plugin of plugins) {
  const target = join(destination, plugin.directory);
  mkdirSync(target, { recursive: true });
  cpSync(join(plugin.path, "plugin.json"), join(target, "plugin.json"));
  cpSync(join(plugin.path, "dist"), join(target, "dist"), { recursive: true });
  console.log("已打包内置插件 " + plugin.id);
}
