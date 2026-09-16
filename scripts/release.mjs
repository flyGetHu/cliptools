import { copyFileSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { createRequire } from "node:module";
import { dirname, join, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import { bumpVersion, checkVersions, root, withReleaseLock } from "./version.mjs";

export function prepareRelease(workspace, increment, build) {
  return withReleaseLock(workspace, () => {
    const version = increment ? bumpVersion(workspace, increment).version : checkVersions(workspace).version;
    // Keep the chosen version on build failure; build:app retries it without another increment.
    build(version);
    return version;
  });
}

export function archiveInstallers({ workspace, targetDirectory, version, platform, arch, startedAt }) {
  const formats = platform === "win32" ? [["nsis", ".exe"], ["msi", ".msi"]] : [["dmg", ".dmg"]];
  const artifacts = [];
  for (const [format, extension] of formats) {
    const directory = join(targetDirectory, "release", "bundle", format);
    let files;
    try { files = readdirSync(directory); }
    catch (error) { if (error.code === "ENOENT") continue; throw error; }
    for (const name of files.sort()) {
      const path = join(directory, name);
      if (name.includes(`_${version}_`) && name.endsWith(extension) && statSync(path).mtimeMs >= startedAt) {
        artifacts.push({ name, path });
      }
    }
  }
  if (!artifacts.length) throw new Error(`未找到本轮生成的 ${version} 安装包，未归档旧产物`);
  const destination = join(workspace, "release", version, `${platform === "win32" ? "windows" : "macos"}-${arch}`);
  mkdirSync(destination, { recursive: true });
  const checksums = artifacts.map(artifact => {
    copyFileSync(artifact.path, join(destination, artifact.name));
    return `${createHash("sha256").update(readFileSync(artifact.path)).digest("hex")}  ${artifact.name}`;
  });
  writeFileSync(join(destination, "SHA256SUMS.txt"), checksums.join("\n") + "\n");
  return { destination, files: artifacts.map(artifact => artifact.name) };
}

function run(command, args, cwd = root) {
  console.log(`\n> ${command === process.execPath ? "node" : command} ${args.join(" ")}`);
  execFileSync(command, args, { cwd, stdio: "inherit" });
}

function buildApp(version) {
  const pnpm = process.env.npm_execpath;
  if (!pnpm) throw new Error("请通过 pnpm build:app 或 pnpm release 运行");
  const cargoDirectory = join(root, "src-tauri");
  run(process.execPath, [pnpm, "build"]);
  run("cargo", ["check", "--locked"], cargoDirectory);
  run("cargo", ["clippy", "--locked", "--all-targets", "--", "-D", "warnings"], cargoDirectory);
  run("cargo", ["fmt", "--check"], cargoDirectory);
  run(process.execPath, [pnpm, "test:scripts"]);
  run(process.execPath, [pnpm, "--filter", "@cliptools/http-plugin", "test"]);
  run("cargo", ["test", "--locked"], cargoDirectory);
  const metadata = JSON.parse(execFileSync("cargo", ["metadata", "--no-deps", "--format-version", "1", "--locked"], {
    cwd: cargoDirectory, encoding: "utf8",
  }));
  const require = createRequire(import.meta.url);
  const cli = join(dirname(require.resolve("@tauri-apps/cli/package.json")), "tauri.js");
  const startedAt = Date.now();
  // Frontend and plugin resources were already built and checked above.
  run(process.execPath, [cli, "build", "--ci", "--config", JSON.stringify({ build: { beforeBuildCommand: null } }), "--", "--locked"]);
  checkVersions();
  const result = archiveInstallers({ workspace: root, targetDirectory: metadata.target_directory, version,
    platform: process.platform, arch: process.arch, startedAt });
  console.log(`\n构建完成：cliptools ${version}\n${result.files.map(file => join(result.destination, file)).join("\n")}\n校验值：${join(result.destination, "SHA256SUMS.txt")}`);
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  try {
    const args = process.argv.slice(2).filter(arg => arg !== "--");
    const dryRun = args.includes("--dry-run");
    const values = args.filter(arg => arg !== "--dry-run");
    const mode = values[0];
    if (!((mode === "release" && values.length <= 2) || (mode === "build" && values.length === 1))) {
      throw new Error("用法：pnpm release [patch|minor|major|X.Y.Z] [--dry-run] | pnpm build:app [--dry-run]");
    }
    if (!["win32", "darwin"].includes(process.platform)) throw new Error("仅支持在 Windows / macOS 本机构建");
    if (process.env.CARGO_BUILD_TARGET) throw new Error("此脚本用于本机构建，请先取消 CARGO_BUILD_TARGET；跨目标构建使用 pnpm tauri build --target");
    if (!process.env.npm_execpath) throw new Error("请通过 pnpm release 或 pnpm build:app 运行");
    const increment = mode === "release" ? values[1] ?? "patch" : null;
    const plan = increment ? bumpVersion(root, increment, true) : { version: checkVersions().version };
    console.log(`${dryRun ? "构建预览" : "开始构建"}：${plan.previous ? `${plan.previous} → ` : ""}${plan.version}\n前端构建 → Rust 检查/格式/lint → 测试 → 安装包 → SHA-256 归档`);
    if (!dryRun) prepareRelease(root, increment, buildApp);
  } catch (error) {
    console.error(`\n构建未完成：${error.message}\n若版本已递增，修复后运行 pnpm build:app 重试同一版本。`);
    process.exitCode = 1;
  }
}
