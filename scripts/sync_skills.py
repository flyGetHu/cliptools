"""Publish the two cliptools user skills to this account's Codex installation."""

import argparse
import hashlib
import json
import os
import sys
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / "skills"
SKILLS = ("cliptools-vault", "cliptools-http")
FILES = ("SKILL.md", "agents/openai.yaml")
MANIFEST = ".cliptools-skills.json"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def reject_link(path):
    if path.is_symlink() or getattr(path, "is_junction", lambda: False)():
        raise ValueError(f"拒绝沿链接写入或发布内容，请核对 {path}")


def read_source(name):
    root = SOURCE / name
    for folder in (SOURCE, root, root / "agents"):
        reject_link(folder)
    files = {}
    for path in root.rglob("*"):
        reject_link(path)
        if path.is_dir():
            continue
        key = path.relative_to(root).as_posix()
        if key not in FILES or not path.is_file():
            raise ValueError(f"未列入发布清单的文件 {path}")
        files[key] = path.read_bytes()
    if set(files) != set(FILES):
        raise ValueError(f"{name} 缺少正文或界面元数据")
    header, sep, body = files["SKILL.md"].decode().partition("\n---\n")
    if (
        not header.startswith("---\n")
        or f"name: {name}" not in header.splitlines()
        or not any(
            line.startswith("description: ") and line.partition(":")[2].strip()
            for line in header.splitlines()
        )
        or not sep
        or not body.strip()
    ):
        raise ValueError(f"{name} 的名称、描述或正文无效")
    if f"${name}" not in files["agents/openai.yaml"].decode():
        raise ValueError(f"{name} 的默认提示未引用此 Skill")
    return files


def publish(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".cliptools-") as stage:
        pending = Path(stage) / "new"
        pending.write_bytes(data)
        os.replace(pending, path)


def sync(target, check):
    reject_link(target)
    index = target / MANIFEST
    reject_link(index)
    previous = json.loads(index.read_text(encoding="utf-8")) if index.exists() else {}
    if not isinstance(previous, dict) or set(previous) - set(SKILLS):
        raise ValueError(f"无法识别同步记录 {index}")

    # Check both destinations before writing either. Never adopt a different
    # skill with the same name or overwrite a local edit to an installed copy.
    updates = {}
    expected = {}
    for name in SKILLS:
        source = read_source(name)
        destination = target / name
        reject_link(destination)
        reject_link(destination / "agents")
        expected[name] = {}
        for key, data in source.items():
            path = destination / key
            reject_link(path)
            expected[name][key] = digest(data)
            if path.exists():
                current = digest(path.read_bytes())
                if current == expected[name][key]:
                    continue
                old = previous.get(name)
                if not isinstance(old, dict) or current != old.get(key):
                    raise ValueError(f"全局文件独立改动或同名冲突，未覆盖 {path}")
            updates[path] = data

    if previous != expected:
        updates[index] = (
            json.dumps(expected, indent=2, sort_keys=True) + "\n"
        ).encode()
    if not updates:
        print(f"已一致 · {', '.join(SKILLS)} · {target}")
        return 0
    if check:
        for path in updates:
            print(f"待同步 {path}")
        return 1
    for path, data in updates.items():
        publish(path, data)
        print(f"已同步 {path}")
    return sync(target, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="只核对，不改全局文件")
    args = parser.parse_args()
    home = Path(os.environ.get("CODEX_HOME") or Path.home() / ".codex").expanduser()
    try:
        return sync(home / "skills", args.check)
    except (OSError, ValueError) as exc:
        print(f"同步停止，请核对源文件和全局副本。{exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
