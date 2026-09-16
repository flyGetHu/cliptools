import test from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, utimesSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { bumpVersion, checkVersions, nextVersion, withReleaseLock } from "../version.mjs";
import { archiveInstallers, prepareRelease } from "../release.mjs";

function fixture(t) {
  const parent = realpathSync(tmpdir());
  const workspace = mkdtempSync(join(parent, "cliptools-release-test-"));
  t.after(() => {
    const resolved = realpathSync(workspace);
    if (dirname(resolved) !== parent || !basename(resolved).startsWith("cliptools-release-test-")) {
      throw new Error("测试清理目录越界");
    }
    rmSync(resolved, { recursive: true, force: true });
  });
  const files = {
    "package.json": '{ "name": "cliptools", "version": "0.1.9", "uncommitted": "keep me" }\r\n',
    "src-tauri/tauri.conf.json": '{"version":"0.1.9","bundle":{"active":true}}\n',
    "src-tauri/Cargo.toml": '[package]\r\nname = "cliptools"\r\nversion = "0.1.9" # keep comment\r\n\r\n[dependencies]\r\nother = { version = "0.1.9" }\r\n',
    "src-tauri/Cargo.lock": '# generated\nversion = 4\n\n[[package]]\nname = "other"\nversion = "0.1.9"\n\n[[package]]\nname = "cliptools"\nversion = "0.1.9"\ndependencies = ["other"]\n\n[[package]]\nname = "last"\nversion = "0.1.9"\n',
    "plugins/builtin.json": '[{"id":"com.cliptools.clipboard","directory":"clipboard"}]',
    "plugins/clipboard/package.json": '{"name":"@cliptools/clipboard-plugin","version":"0.1.9"}',
    "plugins/clipboard/plugin.json": '{"id":"com.cliptools.clipboard","version":"0.1.9","cliptoolsApi":"0"}',
    "plugins/shared-editor/package.json": '{"name":"@cliptools/code-editor","version":"0.1.9"}',
    "pnpm-lock.yaml": "lockfileVersion: '9.0'\n# workspace package versions are not recorded\n",
  };
  for (const [file, contents] of Object.entries(files)) {
    mkdirSync(dirname(join(workspace, file)), { recursive: true });
    writeFileSync(join(workspace, file), contents);
  }
  return { workspace, files };
}

test("increments semantic versions numerically and resets lower components", () => {
  assert.equal(nextVersion("0.1.9"), "0.1.10");
  assert.equal(nextVersion("0.1.9", "minor"), "0.2.0");
  assert.equal(nextVersion("0.1.9", "major"), "1.0.0");
  assert.equal(nextVersion("0.1.9", "0.1.10"), "0.1.10");
  for (const version of ["0.1.9", "0.1.8", "0.0.10", "v0.2.0", "0.2.0-beta.1", "01.2.0", "256.0.0", "0.256.0", "0.1.65536"]) {
    assert.throws(() => nextVersion("0.1.9", version));
  }
  assert.throws(() => nextVersion("255.0.0", "major"));
  assert.throws(() => nextVersion("0.255.0", "minor"));
  assert.throws(() => nextVersion("0.1.65535", "patch"));
});

test("bump synchronizes all first-party packages without changing dependencies or local edits", t => {
  const { workspace, files } = fixture(t);
  const result = bumpVersion(workspace);
  assert.equal(result.version, "0.1.10");
  assert.equal(checkVersions(workspace).version, "0.1.10");
  assert.equal(readFileSync(join(workspace, "package.json"), "utf8"), files["package.json"].replace("0.1.9", "0.1.10"));
  assert.equal(readFileSync(join(workspace, "src-tauri/Cargo.toml"), "utf8"), files["src-tauri/Cargo.toml"].replace('version = "0.1.9" #', 'version = "0.1.10" #'));
  assert.equal(readFileSync(join(workspace, "src-tauri/Cargo.lock"), "utf8"), files["src-tauri/Cargo.lock"].replace('name = "cliptools"\nversion = "0.1.9"', 'name = "cliptools"\nversion = "0.1.10"'));
  assert.equal(readFileSync(join(workspace, "pnpm-lock.yaml"), "utf8"), files["pnpm-lock.yaml"]);
  assert.equal(JSON.parse(readFileSync(join(workspace, "plugins/shared-editor/package.json"), "utf8")).version, "0.1.10");
  assert.equal(JSON.parse(readFileSync(join(workspace, "plugins/clipboard/plugin.json"), "utf8")).cliptoolsApi, "0");
});

test("dry-run and invalid increments leave every source file unchanged", t => {
  const { workspace, files } = fixture(t);
  assert.equal(bumpVersion(workspace, "minor", true).version, "0.2.0");
  assert.throws(() => bumpVersion(workspace, "0.1.8"));
  for (const [file, contents] of Object.entries(files)) assert.equal(readFileSync(join(workspace, file), "utf8"), contents);
});

test("version drift aborts before any file is written", t => {
  const { workspace, files } = fixture(t);
  const path = join(workspace, "plugins/clipboard/plugin.json");
  const changed = files["plugins/clipboard/plugin.json"].replace("0.1.9", "0.1.8");
  writeFileSync(path, changed);
  assert.throws(() => bumpVersion(workspace), /版本不一致/);
  assert.equal(readFileSync(path, "utf8"), changed);
  assert.equal(readFileSync(join(workspace, "package.json"), "utf8"), files["package.json"]);
});

test("new bundled plugins join version synchronization; incomplete plugins fail early", t => {
  const { workspace } = fixture(t);
  writeFileSync(join(workspace, "plugins/builtin.json"), '[{"directory":"http"}]');
  assert.throws(() => bumpVersion(workspace), /缺少/);
  mkdirSync(join(workspace, "plugins/http"));
  writeFileSync(join(workspace, "plugins/http/package.json"), '{"version":"0.1.9"}');
  writeFileSync(join(workspace, "plugins/http/plugin.json"), '{"version":"0.1.9"}');
  bumpVersion(workspace);
  assert.equal(JSON.parse(readFileSync(join(workspace, "plugins/http/plugin.json"), "utf8")).version, "0.1.10");
});

test("failed release preserves its chosen version and allows retry without another bump", t => {
  const { workspace } = fixture(t);
  assert.throws(() => prepareRelease(workspace, "patch", version => {
    assert.equal(version, "0.1.10");
    throw new Error("compiler failed");
  }), /compiler failed/);
  assert.equal(checkVersions(workspace).version, "0.1.10");
  assert.equal(prepareRelease(workspace, null, version => assert.equal(version, "0.1.10")), "0.1.10");
  assert.equal(existsSync(join(workspace, "node_modules/.cache/cliptools/release.lock")), false);
});

test("parallel release/version operations cannot change a build's version", t => {
  const { workspace } = fixture(t);
  withReleaseLock(workspace, () => {
    assert.throws(() => prepareRelease(workspace, "patch", () => assert.fail("must not build")), /已有版本/);
    assert.equal(checkVersions(workspace).version, "0.1.9");
  });
  assert.equal(existsSync(join(workspace, "node_modules/.cache/cliptools/release.lock")), false);
});

test("installer archive excludes old versions and stale builds, and hashes copied artifacts", t => {
  const { workspace } = fixture(t);
  const targetDirectory = join(workspace, "custom-target");
  const directory = join(targetDirectory, "release/bundle/nsis");
  mkdirSync(directory, { recursive: true });
  const stale = join(directory, "cliptools_0.1.10_arm64-setup.exe");
  writeFileSync(stale, "stale current version");
  utimesSync(stale, new Date(0), new Date(0));
  writeFileSync(join(directory, "cliptools_0.1.9_x64-setup.exe"), "old version");
  const name = "cliptools_0.1.10_x64-setup.exe";
  writeFileSync(join(directory, name), "new installer");
  const result = archiveInstallers({ workspace, targetDirectory, version: "0.1.10", platform: "win32", arch: "x64", startedAt: 1000 });
  assert.deepEqual(result.files, [name]);
  assert.equal(readFileSync(join(result.destination, name), "utf8"), "new installer");
  const hash = createHash("sha256").update("new installer").digest("hex");
  assert.equal(readFileSync(join(result.destination, "SHA256SUMS.txt"), "utf8"), `${hash}  ${name}\n`);
});

test("no fresh installer cannot be reported as a successful archive", t => {
  const { workspace } = fixture(t);
  assert.throws(() => archiveInstallers({ workspace, targetDirectory: join(workspace, "target"), version: "0.1.10", platform: "win32", arch: "x64", startedAt: Date.now() }), /未找到本轮/);
  assert.equal(existsSync(join(workspace, "release")), false);
});
