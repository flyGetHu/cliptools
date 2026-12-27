"""Provision a verified Blood release and stage only tested packages in GitHub Actions."""
import argparse
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.dont_write_bytecode = True
from scripts import artifacts, dependencies

BLOOD = {
    ("Linux", "x86_64"): ("linux-x86_64.tar.gz", "e17a873659d8efbc8b772a50fdfda5d4caa34918f03d69b7bbc519028aceda94"),
    ("Darwin", "arm64"): ("macos-arm64.tar.gz", "092cfc0b1a1b47b59e237d0ccf419a0c39ccc57e2f88b348fea947490574fac7"),
    ("Windows", "x86_64"): ("windows-x86_64.zip", "4ccd1918b849cb54553112a2b00e8241a4e9b2b5f195dd6adef20937a86e1ab2"),
}
BLOOD_CHECKSUMS_SHA = "6f925021e0c0ad219ad8d4ae40e6b84ec408a920e2566d9ac9fbfc487053af30"
WINDOWS_INSTALLER = "https://raw.githubusercontent.com/anomalyco/blood/41b020de0f8213cccfbd1d538d937ca0eb4b9c1a/tools/install/install.ps1"
WINDOWS_INSTALLER_SHA = "d9d321a1b85fa34f6dd2ba8ebcf2ab4229d657381c043e84cebd7d6b281574df"


def check_ref(ref, version):
    if ref.startswith("refs/tags/") and ref != f"refs/tags/v{version}":
        raise ValueError(f"Release tag must be v{version}, matching package.blood")


def download(url, dest, sha):
    subprocess.run(["curl.exe" if os.name == "nt" else "curl", "--fail", "--silent", "--show-error",
                    "--location", "--proto", "=https", "--retry", "3", "--max-time", "600",
                    "-o", dest, url], check=True)
    if artifacts.digest(dest) != sha:
        raise ValueError(f"SHA-256 mismatch: {dest.name}")


def setup(target, temp):
    version = dependencies.toolchain_pin()
    suffix, sha = BLOOD[target]
    name = f"blood-{version}-{suffix}"
    archive = temp / name
    release = f"https://github.com/anomalyco/blood/releases/download/v{version}"
    download(f"{release}/{name}", archive, sha)
    home = temp / "blood"
    if target[0] == "Windows":
        # The official installer restores high-precision timestamps in the Windows std store.
        checksums = temp / "SHA256SUMS.txt"
        download(f"{release}/SHA256SUMS.txt", checksums, BLOOD_CHECKSUMS_SHA)
        installer = temp / "install-blood.ps1"
        download(WINDOWS_INSTALLER, installer, WINDOWS_INSTALLER_SHA)
        subprocess.run(["pwsh", "-NoProfile", "-File", installer, "-Version", version, "-ArchivePath", archive,
                        "-ChecksumsPath", checksums, "-ExpectedSha256", sha, "-InstallRoot", home,
                        "-NoPathUpdate", "-SkipDoctor"], check=True)
        binary = home / "bin/blood.exe"
    else:
        home.mkdir()
        subprocess.run(["tar", "-xzf", archive, "-C", home], check=True)
        binary = home / "blood"
    subprocess.run([binary, "--version"], check=True)
    with open(os.environ["GITHUB_PATH"], "a", encoding="utf-8") as path:
        print(binary.parent, file=path)


def package_names(system, version):
    suffixes = {"Linux": ["linux-x86_64.tar.gz"], "Darwin": ["macos.dmg"],
                "Windows": ["windows-x64.zip", "setup.exe"]}
    return [f"cliptools-{version}-{suffix}" for suffix in suffixes[system]]


def collect(root, target, dest):
    source = artifacts.source_id(root)
    system, arch = target
    active = json.loads((root / "build" / artifacts.MANIFEST).read_bytes())
    files = []
    for name in package_names(system, source["version"]):
        package = root / "build" / name
        receipt = package.with_name(name + ".json")
        if package.is_symlink() or receipt.is_symlink():
            raise ValueError(f"Unexpected package link for {name}")
        meta = artifacts.check_package(package, source)
        if (meta["target"]["system"], meta["target"]["arch"]) != (system, arch):
            raise ValueError(f"Unexpected platform for {name}")
        # The installer gets its own set, but must use the exact EXE tested in the ZIP.
        if system == "Windows" and (not meta["build_id"] or meta["build_id"] != active["build_id"] or
                                    meta["files"]["cliptools.exe"] != active["files"]["cliptools.exe"]):
            raise ValueError(f"Windows executable differs from the tested build: {name}")
        files.extend([package, receipt])
    dest.mkdir()
    for path in files:
        shutil.copyfile(path, dest / path.name)
    with (dest / "SHA256SUMS.txt").open("w", encoding="ascii", newline="\n") as sums:
        for path in files:
            print(f"{artifacts.digest(dest / path.name)}  {path.name}", file=sums)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["setup", "package"])
    args = parser.parse_args()
    system = platform.system()
    target = (system, artifacts.target(system, "", [])["arch"])
    if target not in BLOOD:
        parser.error(f"Unsupported runner: {target}")
    version = artifacts.version(ROOT)
    check_ref(os.environ["GITHUB_REF"], version)
    if args.command == "setup":
        setup(target, Path(os.environ["RUNNER_TEMP"]))
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as out:
            print(f"version={version}", file=out)
    else:
        # Windows verification already exercised the portable ZIP. Keep its receipt and reuse
        # the same verified EXE to prepare the installer. Unix verification built the native app.
        flag = "--installer" if system == "Windows" else "--archive"
        subprocess.run([sys.executable, "scripts/build.py", "--skip-build", flag], cwd=ROOT, check=True)
        subprocess.run([sys.executable, "scripts/build.py", "check"], cwd=ROOT, check=True)
        subprocess.run(["git", "diff", "--exit-code", "HEAD", "--"], cwd=ROOT, check=True)
        collect(ROOT, target, ROOT / "build/ci")


if __name__ == "__main__":
    main()
