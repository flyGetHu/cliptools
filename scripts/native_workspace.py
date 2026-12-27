"""Prepare a private Blood workspace from the verified official package cache.

Windows SDK headers include compiler intrinsics. Blood 0.0.24 refuses those in
preprocessed external MSVC translation units. Build the reviewed UI sources
as workspace members, just as for the Linux desktop. The cache is read-only.
"""
import json
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
BLOOD_COMMIT = "41b020de0f8213cccfbd1d538d937ca0eb4b9c1a"
LOCKED = {"abi", "color", "gpu", "motion", "ui", "ui.app", "ui.authority",
          "ui.desktop", "ui.doc", "ui.handoff", "ui.render_plan", "ui.tokens"}
BATCHED = {"pkg/abi", "pkg/ui", "pkg/ui/desktop"}


def package_cache():
    info = json.loads(subprocess.check_output(["blood", "pkg", "info", "ui", "--json"], cwd=ROOT))
    if not info.get("cached") or not info.get("cache_path"):
        raise SystemExit("Run blood pkg fetch before preparing the native workspace")
    return Path(info["cache_path"]).parent


def replace(path, old, new, count=1):
    contents = path.read_text(encoding="utf-8")
    if not old or contents.count(old) != count:
        raise SystemExit(f"Review the native host adapter for {path.name} before updating Blood")
    updated = contents.replace(old, new)
    if updated == contents or (new and updated.count(new) < count):
        raise SystemExit(f"Native host adaptation failed for {path.name}")
    path.write_text(updated, encoding="utf-8", newline="\n")


def locked_paths(text):
    blocks = re.findall(r"LockedDep\s*\{([^{}]*)\}", text)
    if len(blocks) != text.count("LockedDep"):
        raise SystemExit("Malformed dependency in package.lock")
    found = {}
    for block in blocks:
        def field(key):
            matches = re.findall(rf'^\s*{key}:\s*"([^"]+)"', block, re.M)
            if len(matches) != 1:
                raise SystemExit(f"Missing or duplicate {key} in package.lock")
            return matches[0]
        name, path, digest = field("name"), field("path"), field("hash")
        if field("url") != "https://github.com/anomalyco/blood.git" or field("commit") != BLOOD_COMMIT:
            raise SystemExit(f"Unreviewed native dependency: {name}")
        if name not in LOCKED or name in found or path != "pkg/" + name.replace(".", "/") or not re.fullmatch(
                "blake3:[0-9a-f]{64}", digest):
            raise SystemExit(f"Unexpected or duplicate native dependency: {name}")
        found[name] = (digest[7:], path)
    if found.keys() != LOCKED or len({sha for sha, _ in found.values()}) != len(LOCKED):
        raise SystemExit("Review the native dependency set in package.lock")
    return sorted(found.values(), key=lambda item: item[1])


def app_sources(root, platform_dir):
    if platform_dir not in ("linux", "win"):
        raise ValueError("Expected linux or win")
    from scripts import artifacts
    for path in artifacts.source_files(root):
        rel = path.relative_to(root)
        if path.suffix == ".blood" or (rel.parts[:2] == ("platform", platform_dir) and path.suffix in (".c", ".h")) or (
                rel.parent == Path("platform") and path.suffix == ".h"):
            yield rel


def prepare(work, platform_dir):
    # Retain dependency paths but omit upstream test batches and test-only dependencies.
    paths = locked_paths((ROOT / "package.lock").read_text(encoding="utf-8"))
    cache = package_cache()
    members = ["cliptools"]
    for digest, path in paths:
        members.append(path)
        package_root = cache / digest
        if package_root.is_symlink() or any(p.is_symlink() for p in package_root.rglob("*")):
            raise SystemExit(f"Unexpected link in locked dependency: {path}")
        shutil.copytree(package_root, work / path, dirs_exist_ok=True, copy_function=shutil.copyfile,
                        ignore=shutil.ignore_patterns("*_tests.blood"))
        manifest = work / path / "package.blood"
        source = manifest.read_text(encoding="utf-8")
        if path not in BATCHED:
            if "batches:" in source:
                raise SystemExit(f"Unexpected test batches in {path}/package.blood")
            continue
        if source.count("    batches:") != 1 or not re.search(r"\n    batches: \[.*\n    \]\s*\}\s*$", source, re.S):
            raise SystemExit(f"Review test batches in {path}/package.blood")
        manifest.write_text(source.split("    batches:", 1)[0] + "}\n", encoding="utf-8", newline="\n")
    replace(work / "pkg/ui/package.blood", '    test_deps: [Dep { name: "verify" }]', '')
    app = work / 'cliptools'
    for rel in app_sources(ROOT, platform_dir):
        dest = app / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / rel, dest)
    # Embed the validated version in the disposable copy only. macOS reads Info.plist.
    from scripts import artifacts
    replace(app / "platform/update.h", '#define CT_APP_VERSION ""',
            f'#define CT_APP_VERSION "{artifacts.version(app)}"')
    package = app / 'package.blood'
    # The temporary workspace owns the pin. Member manifests must not repeat it.
    from scripts.dependencies import toolchain_pin
    pin = f'    toolchain: "{toolchain_pin(ROOT)}"'
    replace(package, pin + "\n", "")
    replace(package, ', source: .Blood', '', count=3)
    replace(package, ', allow_callbacks: ["blood_ui_live_relayout_cb"]', '')
    packages = ", ".join(f'"{member}"' for member in members)
    workspace = 'Workspace {\n' + pin + '\n    members: [' + packages + '] }\n'
    (work / 'workspace.blood').write_text(workspace, encoding="utf-8", newline="\n")
