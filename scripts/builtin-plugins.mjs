import { readFileSync, realpathSync } from "node:fs";
import { dirname, join, sep } from "node:path";
import { fileURLToPath } from "node:url";

export const root = dirname(dirname(fileURLToPath(import.meta.url)));
export function builtinPlugins() {
  const catalog = JSON.parse(readFileSync(join(root, "plugins/builtin.json"), "utf8"));
  const ids = new Set();
  const directories = new Set();
  const source = realpathSync(join(root, "plugins"));
  return catalog.map(entry => {
    if (!/^[a-z0-9_-]+$/.test(entry.directory) || ids.has(entry.id) || directories.has(entry.directory)) {
      throw new Error("内置插件清单有非法目录或重复项");
    }
    ids.add(entry.id);
    directories.add(entry.directory);
    const directory = realpathSync(join(source, entry.directory));
    if (!directory.startsWith(source + sep)) throw new Error("插件目录越界");
    const manifest = JSON.parse(readFileSync(join(directory, "plugin.json"), "utf8"));
    const pkg = JSON.parse(readFileSync(join(directory, "package.json"), "utf8"));
    if (manifest.id !== entry.id) throw new Error(entry.directory + " 的插件 ID 与内置清单不一致");
    if (!/^@cliptools\/[a-z0-9-]+$/.test(pkg.name)) throw new Error("内置插件包名无效");
    return { ...entry, path: directory, packageName: pkg.name, manifest };
  });
}
