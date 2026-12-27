"""Verify all desktop artifacts against the tag checkout and publish one complete release."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import artifacts, ci

TARGETS = {"linux-x86_64": ("Linux", "x86_64"), "macos-arm64": ("Darwin", "arm64"),
           "windows-x64": ("Windows", "x86_64")}
SUMS = "SHA256SUMS.txt"


def stage(root, downloads, dest, tag):
    source = artifacts.source_id(root)
    version = source["version"]
    if tag != "v" + version:
        raise ValueError("Tag differs from package.blood")
    files = {}
    for target, (system, arch) in TARGETS.items():
        folder = downloads / f"cliptools-{version}-{target}"
        packages = ci.package_names(system, version)
        names = packages + [name + ".json" for name in packages]
        if (folder.is_symlink() or not folder.is_dir() or
                {p.name for p in folder.iterdir()} != set(names) | {SUMS} or
                any(p.is_symlink() or not p.is_file() or not p.stat().st_size for p in folder.iterdir())):
            raise ValueError(f"Missing or unexpected files for {target}")
        expected = {name: artifacts.digest(folder / name) for name in names}
        sums = (folder / SUMS).read_text(encoding="ascii").splitlines()
        if sorted(sums) != sorted(f"{sha}  {name}" for name, sha in expected.items()):
            raise ValueError(f"Checksum mismatch for {target}")
        windows = set()
        for name in packages:
            meta = artifacts.check_package(folder / name, source)
            if (meta["target"]["system"], meta["target"]["arch"]) != (system, arch):
                raise ValueError(f"Wrong platform for {name}")
            if system == "Windows":
                if not meta["build_id"] or not meta["files"]["cliptools.exe"]:
                    raise ValueError("Missing Windows executable identity")
                windows.add((meta["build_id"], meta["files"]["cliptools.exe"]))
        if len(windows) > 1:
            raise ValueError("Windows package identities differ")
        for name, sha in expected.items():
            shutil.copyfile(folder / name, dest / name)
            if artifacts.digest(dest / name) != sha:
                raise ValueError(f"Artifact changed during staging: {name}")
            files[name] = sha
    with (dest / SUMS).open("w", encoding="ascii", newline="\n") as f:
        for name in sorted(files):
            print(f"{files[name]}  {name}", file=f)
    files[SUMS] = artifacts.digest(dest / SUMS)
    return files


def api(path, method="GET", **fields):
    args = ["gh", "api", "--method", method, path]
    if fields:
        args.extend(["--input", "-"])
    return json.loads(subprocess.check_output(args, input=json.dumps(fields).encode() if fields else None))


def check_assets(release, files, partial=False):
    assets = release["assets"]
    actual = {a["name"]: a.get("digest") for a in assets if a["state"] == "uploaded"}
    if len(actual) != len(assets) or any(name not in files or sha != "sha256:" + files[name]
                                         for name, sha in actual.items()):
        raise ValueError("Conflicting or incomplete GitHub asset. No files were replaced.")
    if not partial and set(actual) != set(files):
        raise ValueError("GitHub release is missing assets")
    return set(files) - set(actual)


def publish(repo, tag, sha, dest, files, notes):
    base = f"repos/{repo}"
    def check_tag():
        if api(f"{base}/commits/{tag}")["sha"] != sha:
            raise ValueError("Remote tag differs from the verified checkout")
    check_tag()
    # The tag endpoint cannot find unpublished drafts. Also check the releases list.
    current = None
    for page in range(1, 101):
        releases = api(f"{base}/releases?per_page=100&page={page}")
        current = next((r for r in releases if r["tag_name"] == tag), None)
        if current or len(releases) < 100:
            break
    else:
        raise ValueError("Cannot determine whether this tag already has a release")
    marker = f"<!-- cliptools {tag} {sha} -->"
    if current is None:
        current = api(f"{base}/releases", "POST", tag_name=tag, target_commitish=sha,
                      name=f"cliptools {tag}", body=f"{notes}\n\n{marker}", draft=True,
                      prerelease=False, generate_release_notes=True)
    if current["prerelease"] or (current["draft"] and
                                (marker not in (current["body"] or "") or current["target_commitish"] != sha)):
        raise ValueError("Refusing to change an unrelated draft or prerelease")
    missing = check_assets(current, files, partial=current["draft"])
    if not current["draft"]:
        return current["html_url"]
    if missing:
        subprocess.run(["gh", "release", "upload", tag, "--repo", repo,
                        *(str(dest / n) for n in sorted(missing))], check=True)
    path = f"{base}/releases/{current['id']}"
    draft = api(path)
    if (not draft["draft"] or draft["prerelease"] or draft["tag_name"] != tag or
            draft["target_commitish"] != sha or marker not in (draft["body"] or "")):
        raise ValueError("Release changed during upload")
    check_assets(draft, files)
    check_tag()
    release = api(path, "PATCH", draft=False, make_latest="legacy")
    check_assets(release, files)
    if release["draft"] or release["prerelease"] or release["tag_name"] != tag:
        raise ValueError("Release was not published as a stable version")
    return release["html_url"]


def resolve_run(repo, run_id, event, ref, sha):
    if not re.fullmatch(r"[1-9][0-9]*", run_id):
        raise ValueError("Expected a numeric workflow run ID")
    run = api(f"repos/{repo}/actions/runs/{run_id}")
    tag, commit = run["head_branch"], run["head_sha"]
    if (run["head_repository"]["full_name"] != repo or run["path"] != ".github/workflows/ci.yml" or
            run["event"] != "push" or not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag) or
            not re.fullmatch(r"[0-9a-f]{40}", commit)):
        raise ValueError("Expected a Desktop CI version tag push in this repository")
    if event == "push":
        # The caller is still running. Its needs: desktop gate requires all three successes.
        if ref != "refs/tags/" + tag or sha != commit:
            raise ValueError("Caller differs from the tag build")
    elif event != "workflow_dispatch" or ref != "refs/heads/main" or run["conclusion"] != "success":
        raise ValueError("Backfill requires a successful tag build and a dispatch from main")
    if api(f"repos/{repo}/commits/{tag}")["sha"] != commit:
        raise ValueError("Tag has moved since the build")
    return tag, commit


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("downloads", type=Path)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--publish", action="store_true")
    args = parser.parse_args()
    root = Path.cwd()
    with tempfile.TemporaryDirectory(prefix="cliptools-release-") as tmp:
        dest = Path(tmp)
        files = stage(root, args.downloads, dest, args.tag)
        print(f"Verified {len(files)} assets for {args.tag}.", flush=True)
        if not args.publish:
            return
        sha = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
        repo = os.environ["GITHUB_REPOSITORY"]
        if not re.fullmatch(r"[\w.-]+/[\w.-]+", repo) or os.environ["RELEASE_SHA"] != sha:
            parser.error("Unexpected checkout or repository")
        notes = "Windows x64 提供安装包和便携 ZIP，macOS Apple Silicon 使用 DMG，Linux x86_64 使用 tar.gz。\n\n下载后请对照 SHA256SUMS.txt 校验。每个分发包附有同名 JSON 构建清单。"
        print(publish(repo, args.tag, sha, dest, files, notes))


if __name__ == "__main__":
    main()
