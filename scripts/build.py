#!/usr/bin/env python3
"""Build a complete desktop set. Creating a local package never edits project versions."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from scripts import artifacts


def output(*args, cwd=ROOT, env=None):
    return subprocess.check_output(args, cwd=cwd, env=env, text=True, encoding="utf-8").strip()


def run(*args, cwd=ROOT, env=None):
    subprocess.run(args, cwd=cwd, env=env, check=True)


def mac_sign_identity():
    identity = os.environ.get("CLIPTOOLS_MAC_SIGN_IDENTITY")
    if identity is None:
        return "-"
    if not re.fullmatch(r"[0-9A-Fa-f]{40}", identity):
        raise ValueError("CLIPTOOLS_MAC_SIGN_IDENTITY must be a Developer ID Application certificate fingerprint")
    return identity.upper()


def sign_mac_app(app, identity):
    flags = []
    if identity != "-":
        keychain = os.environ.get("CLIPTOOLS_MAC_KEYCHAIN")
        identities = output("security", "find-identity", "-v", "-p", "codesigning", *([keychain] if keychain else []))
        if not re.search(rf'^\s*\d+\) {identity} "Developer ID Application: ', identities, re.MULTILINE):
            raise ValueError("Expected a valid Developer ID Application identity in the signing keychain")
        flags = ["--options", "runtime", "--timestamp"]
        if keychain:
            flags += ["--keychain", keychain]
    for path in (app / "Contents/Helpers/cliptools-grpc", app):
        run("codesign", "--force", "--sign", identity, *flags, path)


def toolchain(system):
    tools = {"blood": output("blood", "--version"), "go": output("go", "version"),
             "python": platform.python_version()}
    if system == "Darwin":
        tools["mac_sign_identity"] = mac_sign_identity()
    cc = os.environ.get("BLOOD_CC") or shutil.which("clang")
    if cc:
        tools["cc"] = output(cc, "--version").splitlines()[0]
    if system == "Linux":
        for library in ("gtksourceview-4", "gdk-x11-3.0"):
            tools[library] = output("pkg-config", "--modversion", library)
    go_host = output("go", "env", "GOOS", "GOARCH", cwd=ROOT / "platform/grpc",
                     env=dict(os.environ, GOWORK="off")).splitlines()
    expected = {"Windows": "windows", "Darwin": "darwin", "Linux": "linux"}[system]
    arch = artifacts.target(system, "", [])["arch"]
    if go_host != [expected, {"x86_64": "amd64"}.get(arch, arch)] or (system == "Windows" and arch != "x86_64"):
        raise ValueError(f"Expected the native Go target for {system} {arch}, got {go_host}")
    return tools


def build_helper(system, stage):
    env = dict(os.environ, GOWORK="off")
    if system == "Linux":
        env["CGO_ENABLED"] = "0"
    grpc = ROOT / "platform/grpc"
    helper = stage / ("cliptools-grpc.exe" if system == "Windows" else "cliptools-grpc")
    run("go", "build", "-buildvcs=false", "-mod=readonly", "-trimpath", f"-ldflags=-s -w -X cliptools/grpc/updater.Version={artifacts.version(ROOT)}",
        "-o", helper, ".", cwd=grpc, env=env)
    fmt = "{{with .Module}}{{if not .Main}}{{.Path}} {{.Version}}|{{.Dir}}{{end}}{{end}}"
    modules = output("go", "list", "-mod=readonly", "-deps", "-f", fmt, ".", cwd=grpc, env=env)
    goroot = Path(output("go", "env", "GOROOT", cwd=grpc, env=env))
    license_file = goroot / "LICENSE"
    if not license_file.is_file():
        license_file = goroot.parent / "LICENSE"  # Homebrew libexec
    notices = [b"Go\n", license_file.read_bytes()]
    for module in sorted(set(modules.splitlines()) - {""}):
        name, path = module.split("|", 1)
        directory = Path(path)
        license_file = next((directory / n for n in ("LICENSE", "LICENSE.md", "LICENCE")
                             if (directory / n).is_file()), None)
        if not license_file:
            raise ValueError(f"Missing license for {name}")
        notices.extend([f"\n{name}\n".encode(), license_file.read_bytes()])
        notices.extend(f.read_bytes() for f in sorted(directory.glob("NOTICE*")) if f.is_file())
    (stage / "grpc-notices.txt").write_bytes(b"\n".join(notices))


def blood_notices():
    binary = Path(shutil.which("blood")).resolve()
    required = ("LICENSE", "THIRD-PARTY-NOTICES.md", "UNICODE-LICENSE.txt")
    for folder in (binary.parent, binary.parent.parent):
        if all((folder / f).is_file() for f in required):
            return [folder / f for f in required]
    raise ValueError("Blood distribution notices missing. Use the complete toolchain.")


def linux_archive(stage, host, version):
    name = f"cliptools-{version}-linux-{host['arch']}.tar.gz"
    files = {host["binary"]: stage / host["binary"], "cliptools-grpc": stage / "cliptools-grpc",
             "notices/grpc.txt": stage / "grpc-notices.txt", "README.md": ROOT / "README.md"}
    files.update({f"notices/Blood/{p.name}": p for p in blood_notices()})
    with tarfile.open(stage / name, "w:gz") as bundle:
        for path, file in files.items():
            info = bundle.gettarinfo(str(file), "cliptools/" + path)
            info.mode = 0o755 if path in (host["binary"], "cliptools-grpc") else 0o644
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            with file.open("rb") as src:
                bundle.addfile(info, src)
    with tarfile.open(stage / name, "r:gz") as bundle:
        for path, file in files.items():
            if bundle.extractfile("cliptools/" + path).read() != file.read_bytes():
                raise ValueError(f"Incorrect archive entry: {path}")
    return name


def windows_stage(stage, version, mode, build_id):
    run("powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
        ROOT / "installer/build-installer.ps1", "-StageDir", stage, "-StageMode", mode,
        "-StageVersion", version, "-StageId", build_id)


def mac_stage(stage, version, mode):
    run("bash", ROOT / "installer/macos/build-app.sh", "--stage", stage, version, mode)


def compile_runtime(stage, host, source):
    system, binary = host["system"], host["binary"]
    run(sys.executable, "scripts/dependencies.py")
    build_helper(system, stage)
    if system == "Linux":
        from scripts import linux
        linux.run_desktop(["build", *host["args"], "-o", str(stage / binary)])
    elif system == "Windows":
        run(sys.executable, "scripts/windows.py", "build", stage / binary)
    else:
        run("blood", "build", "cliptools.main", "-o", stage / binary)
    if system == "Darwin":
        mac_stage(stage, source["version"], "app")
    if system == "Windows":
        # The embedded ID must exist before injection. Hash the final PE separately in the manifest.
        inputs = "".join(artifacts.digest(stage / f) for f in runtime_names(host))
        suffix = hashlib.sha256((source["sha256"] + inputs).encode()).hexdigest()[:16].upper()
        build_id = source["version"] + "-" + suffix
        windows_stage(stage, source["version"], "inject", build_id)
        return build_id
    return None


def runtime_names(host):
    if host["system"] == "Darwin":
        return ["cliptools", "cliptools.app"]
    if host["system"] == "Windows":
        return ["cliptools.exe", "cliptools-grpc.exe", "cliptools.pdb", "grpc-notices.txt"]
    return [host["binary"], "cliptools-grpc", "grpc-notices.txt"]


def validate_runtime(stage, host, version):
    if host["system"] == "Darwin":
        contents = stage / "cliptools.app/Contents"
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        if info.get("CFBundleIdentifier") != "com.flygethu.cliptools.native" or \
                any(info.get(k) != version for k in ("CFBundleVersion", "CFBundleShortVersionString")):
            raise ValueError("Unexpected macOS bundle identity")
        for path in ("MacOS/cliptools", "Helpers/cliptools-grpc", "Resources/grpc-notices.txt"):
            if not (contents / path).is_file():
                raise ValueError(f"Missing bundle file: {path}")
            if not path.startswith("Resources/") and not os.access(contents / path, os.X_OK):
                raise ValueError(f"Bundle executable not runnable: {path}")
        run("codesign", "--verify", "--strict", "--deep", "--verbose", stage / "cliptools.app")
    for name in runtime_names(host):
        path = stage / name
        exists = path.is_dir() if name == "cliptools.app" else path.is_file()
        if not exists or not path.stat().st_size:
            raise ValueError(f"Missing runtime output: {name}")
        if name not in ("cliptools.app", "grpc-notices.txt", "cliptools.pdb") and not os.access(path, os.X_OK):
            raise ValueError(f"Output is not executable: {name}")


def package_runtime(stage, host, version, kind, build_id):
    if host["system"] == "Linux":
        return linux_archive(stage, host, version)
    if host["system"] == "Darwin":
        mac_stage(stage, version, "dmg")
        return f"cliptools-{version}-macos.dmg"
    windows_stage(stage, version, kind, build_id)
    if kind == "installer":
        return f"cliptools-{version}-setup.exe"
    name = f"cliptools-{version}-windows-x64.zip"
    with zipfile.ZipFile(stage / name) as archive:
        if archive.testzip() or archive.read("cliptools.exe") != (stage / "cliptools.exe").read_bytes():
            raise ValueError("The portable ZIP does not contain the final executable")
    return name


def assemble(out, host, kind=None, skip=False):
    with artifacts.workspace(out) as tmp:
        stage = tmp / "files"
        stage.mkdir()
        source = artifacts.source_id(ROOT)
        tools = toolchain(host["system"])
        if skip:
            folder, previous = artifacts.check(out, source, host, tools)
            for name in runtime_names(host):
                artifacts.copy_item(folder / name, stage / name)
            expected = {name: sha for name, sha in previous["files"].items() if name != previous["package"]}
            if artifacts.inventory(stage) != expected:
                raise ValueError("Runtime changed during reuse")
            build_id = previous["build_id"]
        else:
            build_id = compile_runtime(stage, host, source)
            if host["system"] == "Darwin":
                sign_mac_app(stage / "cliptools.app", tools["mac_sign_identity"])
        validate_runtime(stage, host, source["version"])
        package = None
        if kind:
            before = artifacts.inventory(stage)
            package = package_runtime(stage, host, source["version"], kind, build_id)
            after = artifacts.inventory(stage)
            if not after.pop(package, None) or after != before:
                raise ValueError("Missing package or unexpected change to runtime during packaging")
        if source != artifacts.source_id(ROOT):
            raise ValueError("Build inputs changed during compilation. Retry with a stable source tree.")
        meta = artifacts.publish(out, stage, source, host, tools, package, build_id)
    print(f"Built {source['version']} from {source['sha256']} -> {out / artifacts.MANIFEST}")
    if package:
        print(out / package)
    return meta


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", nargs="?", choices=["build", "check", "version"], default="build")
    parser.add_argument("--package", type=Path, help="with check: verify a package and its adjacent .json")
    parser.add_argument("--set", dest="new_version", metavar="X.Y.Z", help="explicit version update only")
    package = parser.add_mutually_exclusive_group()
    package.add_argument("--archive", action="store_true", help="also create a local tar.gz, DMG or portable ZIP")
    package.add_argument("--installer", action="store_true", help="also create the Windows installer")
    parser.add_argument("--skip-build", action="store_true", help="reuse a verified local set")
    args = parser.parse_args(argv)
    if args.package and args.action != "check":
        parser.error("--package only applies to check")
    if args.new_version is not None and args.action != "version":
        parser.error("--set only applies to version")
    if args.action != "build" and (args.skip_build or args.archive or args.installer):
        parser.error("Package flags only apply to a build")
    if args.action == "version":
        print(artifacts.version(ROOT, args.new_version))
        return
    system = platform.system()
    if system not in ("Windows", "Darwin", "Linux") or (args.installer and system != "Windows"):
        parser.error("Unsupported platform or installer format")
    binary = "cliptools.exe" if system == "Windows" else "cliptools"
    host = artifacts.target(system, binary, ["cliptools.main"])
    out = ROOT / "build"
    if args.action == "check":
        source = artifacts.source_id(ROOT)
        if args.package:
            meta = artifacts.check_package(args.package, source)
        else:
            _, meta = artifacts.check(out, source, host)
        print(f"Verified {meta['set']} from {meta['source']['sha256']}")
        return
    kind = "installer" if args.installer else "archive" if args.archive else None
    assemble(out, host, kind, args.skip_build)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, RuntimeError, subprocess.CalledProcessError, KeyError, zipfile.BadZipFile) as exc:
        sys.exit(f"Build failed: {exc}")
