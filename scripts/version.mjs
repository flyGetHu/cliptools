import { closeSync, existsSync, mkdirSync, openSync, readFileSync, readdirSync, unlinkSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

export const root = fileURLToPath(new URL("../", import.meta.url));

export function parseVersion(version) {
  if (typeof version !== "string" || !/^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$/.test(version)) {
    throw new Error("版本必须为稳定版 X.Y.Z，例如 0.1.1（不含 v 前缀或预发布后缀）");
  }
  const parts = version.split(".").map(Number);
  // Keep every release installable by Windows MSI as well as NSIS and macOS.
  if (parts.some((part, index) => part > [255, 255, 65535][index])) {
    throw new Error("版本超出 Windows 安装包范围：主/次版本 ≤ 255，补丁版本 ≤ 65535");
  }
  return parts;
}

export function nextVersion(current, increment = "patch") {
  const parts = parseVersion(current);
  const index = ["major", "minor", "patch"].indexOf(increment);
  if (index >= 0) {
    parts[index] += 1;
    parts.fill(0, index + 1);
  } else {
    const requested = parseVersion(increment);
    const difference = requested.findIndex((value, i) => value !== parts[i]);
    if (difference < 0 || requested[difference] < parts[difference]) {
      throw new Error(`新版本必须大于当前版本 ${current}`);
    }
    return increment;
  }
  const next = parts.join(".");
  parseVersion(next);
  return next;
}

function jsonEntry(workspace, file) {
  const before = readFileSync(join(workspace, file), "utf8");
  const data = JSON.parse(before);
  parseVersion(data.version);
  const matches = [...before.matchAll(/("version"\s*:\s*")([^"\r\n]+)(")/g)];
  if (matches.length !== 1 || matches[0][2] !== data.version) {
    throw new Error(`${file} 的顶层版本字段无法唯一定位`);
  }
  return {
    file, before, version: data.version,
    render: version => before.replace(/("version"\s*:\s*")([^"\r\n]+)(")/, (_, prefix, _old, suffix) => prefix + version + suffix),
  };
}

function tomlEntry(workspace, file, sectionPattern) {
  const before = readFileSync(join(workspace, file), "utf8");
  const sections = [...before.matchAll(sectionPattern)];
  if (sections.length !== 1) throw new Error(`${file} 中无法唯一定位 cliptools 包`);
  const section = sections[0];
  const versions = [...section[0].matchAll(/^(version\s*=\s*")([^"\r\n]+)(")/gm)];
  if (versions.length !== 1) throw new Error(`${file} 的包版本字段无效`);
  const version = versions[0];
  parseVersion(version[2]);
  const start = section.index + version.index + version[1].length;
  return {
    file, before, version: version[2],
    render: next => before.slice(0, start) + next + before.slice(start + version[2].length),
  };
}

export function versionEntries(workspace = root) {
  const files = ["package.json", "src-tauri/tauri.conf.json"];
  // All workspace packages under plugins/* ship with the application, including shared UI.
  const directories = readdirSync(join(workspace, "plugins"), { withFileTypes: true })
    .filter(entry => entry.isDirectory()).map(entry => entry.name).sort();
  for (const directory of directories) {
    for (const name of ["package.json", "plugin.json"]) {
      const file = `plugins/${directory}/${name}`;
      if (existsSync(join(workspace, file))) files.push(file);
    }
  }
  const catalog = JSON.parse(readFileSync(join(workspace, "plugins/builtin.json"), "utf8"));
  for (const plugin of catalog) {
    if (!/^[a-z0-9_-]+$/.test(plugin.directory)) throw new Error("内置插件目录无效");
    for (const name of ["package.json", "plugin.json"]) {
      if (!files.includes(`plugins/${plugin.directory}/${name}`)) {
        throw new Error(`内置插件 ${plugin.directory} 缺少 ${name}`);
      }
    }
  }
  return [
    ...files.map(file => jsonEntry(workspace, file)),
    tomlEntry(workspace, "src-tauri/Cargo.toml", /^\[package\][\s\S]*?(?=^\[|(?![\s\S]))/gm),
    tomlEntry(workspace, "src-tauri/Cargo.lock", /^\[\[package\]\]\r?\nname = "cliptools"\r?\n[\s\S]*?(?=^\[\[package\]\]|(?![\s\S]))/gm),
  ];
}

export function checkVersions(workspace = root) {
  const entries = versionEntries(workspace);
  const version = entries[0].version;
  const mismatches = entries.filter(entry => entry.version !== version);
  if (mismatches.length) {
    throw new Error(`版本不一致，应为 ${version}：\n${mismatches.map(entry => `  ${entry.file}: ${entry.version}`).join("\n")}\n请先恢复版本一致，再递增或构建。`);
  }
  return { version, entries };
}

export function bumpVersion(workspace = root, increment = "patch", dryRun = false) {
  const { version: previous, entries } = checkVersions(workspace);
  const version = nextVersion(previous, increment);
  const changes = entries.map(entry => ({ ...entry, after: entry.render(version) }));
  if (!dryRun) {
    // Validate and prepare every file before writing; restore completed writes on I/O failure.
    const written = [];
    try {
      for (const change of changes) {
        written.push(change);
        writeFileSync(join(workspace, change.file), change.after);
      }
    } catch (error) {
      const failures = [];
      for (const change of written.reverse()) {
        try { writeFileSync(join(workspace, change.file), change.before); }
        catch { failures.push(change.file); }
      }
      if (failures.length) throw new Error(`版本写入失败，以下文件未能恢复：${failures.join(", ")}`, { cause: error });
      throw error;
    }
  }
  return { previous, version, files: changes.map(change => change.file) };
}

export function withReleaseLock(workspace, action) {
  const lock = join(workspace, "node_modules", ".cache", "cliptools", "release.lock");
  mkdirSync(dirname(lock), { recursive: true });
  let handle;
  try { handle = openSync(lock, "wx"); }
  catch (error) {
    if (error.code !== "EEXIST") throw error;
    throw new Error(`已有版本/构建任务在运行。若上次异常退出，请确认任务已停止后删除 ${lock}`);
  }
  try {
    writeFileSync(handle, JSON.stringify({ pid: process.pid, startedAt: new Date().toISOString() }));
    return action();
  } finally {
    closeSync(handle);
    unlinkSync(lock);
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  try {
    const args = process.argv.slice(2).filter(arg => arg !== "--");
    const dryRun = args.includes("--dry-run");
    const values = args.filter(arg => arg !== "--dry-run");
    if (values[0] === "check" && values.length === 1 && !dryRun) {
      const { version, entries } = checkVersions();
      console.log(`版本一致：${version}（${entries.length} 个文件）`);
    } else if (values[0] === "bump" && values.length <= 2) {
      const change = withReleaseLock(root, () => bumpVersion(root, values[1] ?? "patch", dryRun));
      console.log(`${dryRun ? "预览" : "已递增"}：${change.previous} → ${change.version}\n${change.files.join("\n")}`);
    } else {
      throw new Error("用法：pnpm version:check | pnpm version:bump [patch|minor|major|X.Y.Z] [--dry-run]");
    }
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
