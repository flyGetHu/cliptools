"""Source identity and local publication of complete, independently verifiable build sets."""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import tempfile
import uuid

MANIFEST = "cliptools-build.json"
VERSION = re.compile(rb'(?m)^[ \t]*version:[ \t]*"([^"\r\n]*)"')
SOURCE_DIRS = (".agents", ".github", "docs", "http", "installer", "json", "mcp", "platform", "scripts", "skills", "tests", "ui")
SOURCE_TYPES = set(".blood .cmd .md .lock .py .ps1 .sh .yaml .yml .c .h .m .go .mod .sum .proto .ico .isl .iss .plist .ttf .txt".split())


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as src:
        for block in iter(lambda: src.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def validate_version(text):
    if not re.fullmatch(r"(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}", text) or \
            any(int(n) > 65535 for n in text.split(".")):
        raise ValueError("Expected version X.Y.Z (0..65535, no leading zeroes). Use version --set X.Y.Z explicitly.")
    return text


def version(root, new=None):
    path = root / "package.blood"
    original = path.read_bytes()
    matches = list(VERSION.finditer(original))
    if len(matches) != 1:
        raise ValueError("Expected exactly one version in package.blood")
    start, end = matches[0].span(1)
    old = original[start:end].decode("ascii")
    if new is None:
        return validate_version(old)
    validate_version(new)
    if new != old:
        with tempfile.TemporaryDirectory(dir=root, prefix=".version-") as tmp:
            changed = Path(tmp) / path.name
            changed.write_bytes(original[:start] + new.encode("ascii") + original[end:])
            shutil.copymode(path, changed)
            if path.read_bytes() != original:
                raise ValueError("package.blood changed during the version update")
            os.replace(changed, path)
    return new


def source_files(root):
    # Same inputs for a Git checkout (including local changes) and an unpacked source ZIP.
    # Never descend into caches, build outputs, or per-user configuration.
    # A new Blood namespace must affect reuse as soon as the host picks it up.
    def fail(exc):
        raise exc

    for base, dirs, files in os.walk(root, onerror=fail):
        folder = Path(base)
        dirs[:] = [name for name in dirs if name != "build" and
                   (not name.startswith(".") or (folder == root and name in SOURCE_DIRS))]
        for name in dirs:
            if (folder / name).is_symlink():
                raise ValueError(f"Unexpected source link: {(folder / name).relative_to(root)}")
        for name in files:
            path = folder / name
            rel = path.relative_to(root)
            listed = len(rel.parts) == 1 or rel.parts[0] in SOURCE_DIRS
            if path.is_symlink() and (listed or path.suffix == ".blood"):
                raise ValueError(f"Unexpected source link: {rel}")
            if not path.is_file():
                continue
            if path.suffix == ".blood" or (listed and (path.suffix in SOURCE_TYPES or
                                                       name in (".gitignore", ".gitattributes"))):
                yield path


def source_id(root):
    index = {p.relative_to(root).as_posix(): digest(p) for p in source_files(root)}
    encoded = json.dumps(index, sort_keys=True, separators=(",", ":")).encode("utf-8")
    locks = {name: index[name] for name in ("package.lock", "platform/grpc/go.mod", "platform/grpc/go.sum")}
    return {"version": version(root), "sha256": hashlib.sha256(encoded).hexdigest(),
            "files": len(index), "locks": locks}


def target(system, binary, args):
    machine = platform.machine().lower()
    arch = {"amd64": "x86_64", "aarch64": "arm64"}.get(machine, machine)
    return {"system": system, "arch": arch, "binary": binary, "args": args}


def inventory(folder):
    files = {}
    for path in sorted(folder.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"Unexpected link in build set: {path.name}")
        if path.is_file() and path != folder / MANIFEST:
            if not path.stat().st_size:
                raise ValueError(f"Empty output: {path.name}")
            files[path.relative_to(folder).as_posix()] = digest(path)
    return files


def check_symbols(folder, meta):
    archived = json.loads((folder / MANIFEST).read_bytes())
    if (archived["source"] != meta["source"] or archived["build_id"] != meta["build_id"]
            or archived["target"] != meta["target"]):
        raise ValueError("Symbol archive identity mismatch")
    for name in ("cliptools.exe", "cliptools.pdb"):
        if archived["files"][name] != meta["files"][name] or digest(folder / name) != meta["files"][name]:
            raise ValueError(f"Symbol archive mismatch: {name}")


def check_package(package, source):
    """Verify a distribution and its sidecar on a fresh checkout, without local build sets."""
    meta = json.loads(package.with_name(package.name + ".json").read_bytes())
    if (meta.get("schema") != 1 or meta["source"] != source or meta["package"] != package.name
            or meta["files"][package.name] != digest(package)):
        raise ValueError("Package or source differs from its manifest")
    return meta


def linux_launcher(set_id):
    # Blood 0.0.21 rejects *any* symlink below the project, even inside build/.
    # exec the actual ELF in its own set so /proc/self/exe keeps the matching helper.
    return ('#!/bin/sh\nexec "${0%/*}/sets/' + set_id + '/${0##*/}" "$@"\n').encode("ascii")


def check(out, source, host, tools=None):
    """Verify the selected set *and* exposed paths before using any earlier binaries."""
    raw = (out / MANIFEST).read_bytes()
    meta = json.loads(raw)
    if meta.get("schema") != 1 or not re.fullmatch("[a-f0-9]{32}", meta.get("set", "")):
        raise ValueError("Unknown build manifest")
    if meta["source"] != source or meta["target"] != host or (tools is not None and meta["tools"] != tools):
        raise ValueError("Source, target or toolchain differs. Rebuild without skipping compilation.")
    folder = out / "sets" / meta["set"]
    if folder.is_symlink() or (folder / MANIFEST).read_bytes() != raw or inventory(folder) != meta["files"]:
        raise ValueError("Build set differs from its manifest")
    for name, expected in meta["files"].items():
        if host["system"] == "Linux" and name in (host["binary"], "cliptools-grpc"):
            if (out / name).is_symlink() or not all(os.access(d / name, os.X_OK) for d in (out, folder)):
                raise ValueError(f"Missing Linux executable: {name}")
            if name == host["binary"]:
                expected = hashlib.sha256(linux_launcher(meta["set"])).hexdigest()
        if digest(out / name) != expected:
            raise ValueError(f"Published file changed: {name}")
    if host["system"] == "Windows" and not meta.get("build_id"):
        raise ValueError("Missing Windows build identifier")
    if meta.get("build_id"):
        build_id = meta["build_id"]
        if not re.fullmatch(re.escape(source["version"]) + "-[0-9A-F]{16}", build_id):
            raise ValueError("Invalid Windows build identifier")
        check_symbols(out / "symbols" / build_id, meta)
    if meta.get("package") and (out / (meta["package"] + ".json")).read_bytes() != raw:
        raise ValueError("Package manifest mismatch")
    return folder, meta


@contextmanager
def workspace(out):
    """Serialize writers without leaving a stale busy flag after process termination."""
    out.mkdir(parents=True, exist_ok=True)
    with (out / ".cliptools.lock").open("a+b") as lock:
        try:
            if os.name == "nt":
                import msvcrt
                lock.seek(0)
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as exc:
            raise RuntimeError(f"Build directory is busy: {out}") from exc
        with tempfile.TemporaryDirectory(prefix=".stage-", dir=out) as tmp:
            yield Path(tmp)


def copy_item(src, dest):
    if src.is_dir():
        shutil.copytree(src, dest)
    else:
        shutil.copy2(src, dest)


def switch(out, links, names):
    """Commit the manifest last. Backups survive even a failure to roll back."""
    backup = Path(tempfile.mkdtemp(dir=out, prefix=".previous-"))
    restored = []
    try:
        for name in names:
            old, new, saved = out / name, links / name, backup / name
            old.parent.mkdir(exist_ok=True, parents=True)
            saved.parent.mkdir(exist_ok=True, parents=True)
            if old.is_symlink():
                # One-time migration of the former Linux aliases. Never follow them.
                target = os.readlink(old)
                if not re.fullmatch("sets/[0-9a-f]{32}/" + re.escape(name), target):
                    raise ValueError(f"Unexpected output link: {old}")
                saved.symlink_to(target)
            elif old.is_dir():
                if not new.is_dir() or name != "cliptools.app":
                    raise ValueError(f"Unexpected output directory: {old}")
                info = plistlib.loads((old / "Contents/Info.plist").read_bytes())
                if info.get("CFBundleIdentifier") != "com.flygethu.cliptools.native":
                    raise ValueError(f"Unexpected existing application: {old}")
                old.rename(saved)
            elif old.exists():
                if not old.is_file() or new.is_dir():
                    raise ValueError(f"Unexpected output: {old}")
                shutil.copy2(old, saved)
            try:
                os.replace(new, old)
            except BaseException:
                if saved.is_dir() and not saved.is_symlink():
                    saved.rename(old)
                raise
            restored.append(name)
    except BaseException:
        for name in reversed(restored):
            old, saved = out / name, backup / name
            if old.is_dir() and not old.is_symlink():
                old.rename(links / name)
            if saved.exists() or saved.is_symlink():
                os.replace(saved, old)
            elif old.exists() or old.is_symlink():
                old.unlink()
        shutil.rmtree(backup, ignore_errors=True)
        raise
    shutil.rmtree(backup, ignore_errors=True)


def publish(out, stage, source, host, tools, package=None, build_id=None):
    """The immutable directory is the authoritative bundle. Legacy paths remain usable."""
    files = inventory(stage)
    if host["binary"] not in files or (package and package not in files):
        raise ValueError("Cannot publish incomplete build")
    for directory in ("sets", "symbols"):
        if (out / directory).is_symlink():
            raise ValueError(f"Unexpected output link: {directory}")
    set_id = uuid.uuid4().hex
    meta = dict(schema=1, set=set_id, source=source, target=host, tools=tools,
                files=files, package=package, build_id=build_id)
    raw = (json.dumps(meta, indent=2, sort_keys=True) + "\n").encode("utf-8")
    links = stage.parent / "publish"
    links.mkdir()
    folder = out / "sets" / set_id
    names = []
    for item in sorted(stage.iterdir()):
        name = item.name
        if host["system"] == "Linux" and name == host["binary"]:
            (links / name).write_bytes(linux_launcher(set_id))
            (links / name).chmod(0o755)
        else:
            copy_item(item, links / name)
        names.append(name)
    for name, expected in files.items():
        if host["system"] == "Linux" and name == host["binary"]:
            expected = hashlib.sha256(linux_launcher(set_id)).hexdigest()
        if digest(links / name) != expected:
            raise ValueError(f"Failed to stage output: {name}")
    if build_id:
        symbol_name = f"symbols/{build_id}"
        symbols = links / symbol_name
        if (out / symbol_name).exists():
            check_symbols(out / symbol_name, meta)
        else:
            symbols.mkdir(parents=True)
            for name in ("cliptools.exe", "cliptools.pdb"):
                shutil.copy2(stage / name, symbols)
            (symbols / MANIFEST).write_bytes(raw)
            check_symbols(symbols, meta)
            names.append(symbol_name)
    if package:
        (links / (package + ".json")).write_bytes(raw)
        names.append(package + ".json")
    (stage / MANIFEST).write_bytes(raw)
    (links / MANIFEST).write_bytes(raw)
    folder.parent.mkdir(exist_ok=True)
    stage.rename(folder)
    try:
        switch(out, links, [*names, MANIFEST])
    except BaseException:
        shutil.rmtree(folder, ignore_errors=True)
        raise
    return meta
