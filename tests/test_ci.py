"""Exercise the release guards without a network, signing identities or a compiler."""
import json
import os
import subprocess
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import artifacts, ci, release


class ReleaseTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.build = self.root / "build"
        self.dest = self.build / "ci"
        self.build.mkdir()
        (self.root / "package.blood").write_text('version: "1.2.3"\n')
        (self.root / "platform/grpc").mkdir(parents=True)
        for name in ("package.lock", "platform/grpc/go.mod", "platform/grpc/go.sum"):
            (self.root / name).write_bytes(b"fixture")
        self.source = artifacts.source_id(self.root)

    def test_release_tag_must_match_exact_version(self):
        for ref in ("refs/pull/1/merge", "refs/heads/main", "refs/tags/v1.2.3"):
            ci.check_ref(ref, self.source["version"])
        for tag in ("v1.2.4", "1.2.3", "v1.2.3-rc.1", "v1.02.3"):
            with self.assertRaisesRegex(ValueError, "must be v1.2.3"):
                ci.check_ref("refs/tags/" + tag, self.source["version"])

    def test_reject_corrupt_download_before_extraction(self):
        target = ("Linux", "x86_64")
        with patch.object(ci.subprocess, "run") as run:
            run.side_effect = lambda args, **kw: args[-2].write_bytes(b"corrupted")
            with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                ci.setup(target, self.root)
            run.assert_called_once()
        self.assertFalse((self.root / "blood").exists())

    def test_windows_installer_gets_pinned_checksums_and_archive(self):
        target = ("Windows", "x86_64")
        with patch.object(ci, "download") as download, patch.object(ci.subprocess, "run") as run, \
                patch.dict(os.environ, GITHUB_PATH=str(self.root / "path")):
            ci.setup(target, self.root)
        args = run.call_args_list[0].args[0]
        for flag, sha in (("-ArchivePath", ci.BLOOD[target][1]), ("-ChecksumsPath", ci.BLOOD_CHECKSUMS_SHA)):
            path = args[args.index(flag) + 1]
            self.assertTrue(any(c.args[1:] == (path, sha) for c in download.call_args_list))
        self.assertEqual(args[args.index("-ExpectedSha256") + 1], ci.BLOOD[target][1])

    def packages(self, target):
        system, arch = target
        names = ci.package_names(system, self.source["version"])
        for name in names:
            package = self.build / name
            package.write_bytes(name.encode())
            meta = dict(schema=1, source=self.source, target=dict(system=system, arch=arch),
                        package=name, files={name: artifacts.digest(package)}, build_id=None)
            if system == "Windows":
                meta.update(build_id="1.2.3-0123456789ABCDEF")
                meta["files"]["cliptools.exe"] = "e" * 64
            (self.build / (name + ".json")).write_text(json.dumps(meta))
        (self.build / artifacts.MANIFEST).write_text(json.dumps(meta))
        return names

    def test_stage_only_windows_distributions_and_check_every_checksum(self):
        target = ("Windows", "x86_64")
        names = self.packages(target)
        (self.build / "cliptools.pdb").write_bytes(b"private symbols")
        ci.collect(self.root, target, self.dest)
        files = set(names) | {name + ".json" for name in names}
        self.assertEqual({p.name for p in self.dest.iterdir()}, files | {"SHA256SUMS.txt"})
        sums = (self.dest / "SHA256SUMS.txt").read_text().splitlines()
        self.assertCountEqual(sums, [f"{artifacts.digest(self.dest / f)}  {f}" for f in files])

    def test_reject_mixed_windows_executables(self):
        target = ("Windows", "x86_64")
        name, _ = self.packages(target)
        receipt = self.build / (name + ".json")
        for field, value in (("files", {"cliptools.exe": "a" * 64}), ("build_id", "other")):
            original = json.loads(receipt.read_bytes())
            original[field] = {**original[field], **value} if field == "files" else value
            receipt.write_text(json.dumps(original))
            with self.assertRaisesRegex(ValueError, "Windows executable"):
                ci.collect(self.root, target, self.dest)
            self.assertFalse(self.dest.exists())
            self.packages(target)

    def prepare_release(self):
        downloads = self.root / "downloads"
        for target, system in release.TARGETS.items():
            self.packages(system)
            folder = downloads / f"cliptools-1.2.3-{target}"
            folder.parent.mkdir(exist_ok=True)
            ci.collect(self.root, system, folder)
        self.dest.mkdir()
        return downloads

    def test_release_requires_all_three_platforms_and_one_checksum_file(self):
        downloads = self.prepare_release()
        assets = release.stage(self.root, downloads, self.dest, "v1.2.3")
        self.assertEqual(len(assets), 9)
        sums = (self.dest / release.SUMS).read_text().splitlines()
        self.assertEqual(sums, [f"{assets[name]}  {name}" for name in sorted(assets) if name != release.SUMS])
        windows = downloads / "cliptools-1.2.3-windows-x64"
        with self.assertRaisesRegex(ValueError, "Tag"):
            release.stage(self.root, downloads, self.dest, "v1.2.4")
        (windows / release.SUMS).write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "Missing"):
            release.stage(self.root, downloads, self.dest, "v1.2.3")
        (windows / release.SUMS).write_bytes(b"wrong")
        with self.assertRaisesRegex(ValueError, "Checksum"):
            release.stage(self.root, downloads, self.dest, "v1.2.3")
        windows.rename(downloads / "unrelated")
        with self.assertRaisesRegex(ValueError, "Missing"):
            release.stage(self.root, downloads, self.dest, "v1.2.3")

    @patch.object(release, "api")
    def test_backfill_rejects_pr_branch_failure_and_retargeting(self, api):
        repo, sha = "owner/repo", "a" * 40
        run = dict(head_repository={"full_name": repo}, path=".github/workflows/ci.yml",
                   head_branch="v1.2.3", head_sha=sha, event="push", conclusion="success")
        api.side_effect = lambda path: run if "runs/" in path else {"sha": sha}
        args = (repo, "17", "workflow_dispatch", "refs/heads/main", "b" * 40)
        self.assertEqual(release.resolve_run(*args), ("v1.2.3", sha))
        self.assertEqual(release.resolve_run(repo, "17", "push", "refs/tags/v1.2.3", sha), ("v1.2.3", sha))
        for key, value in (("event", "pull_request"), ("head_branch", "main"), ("conclusion", "failure"),
                           ("path", "other.yml"), ("head_sha", "c" * 40)):
            with self.subTest(key), patch.dict(run, {key: value}), self.assertRaises(ValueError):
                release.resolve_run(*args)
        with self.assertRaises(ValueError):
            release.resolve_run(repo, "17", "push", "refs/tags/v1.2.4", sha)

    def test_only_publish_after_verifying_uploaded_digests(self):
        sha, digest = "b" * 40, "d" * 64
        draft = dict(id=1, draft=True, prerelease=False, target_commitish=sha, tag_name="v1.2.3",
                     body=f"<!-- cliptools v1.2.3 {sha} -->", assets=[])
        asset = dict(name="file", state="uploaded", digest="sha256:" + digest)
        complete = dict(draft, assets=[asset])
        published = dict(complete, draft=False, html_url="url")
        args = ("o/r", "v1.2.3", sha, self.dest, {"file": digest}, "release")
        with patch.object(release, "api", side_effect=[{"sha": sha}, [], draft, complete, {"sha": sha}, published]) as api, \
                patch.object(subprocess, "run") as upload:
            self.assertEqual(release.publish(*args), "url")
            upload.assert_called_once()
            self.assertEqual(api.call_args.args[1], "PATCH")
        with patch.object(release, "api", side_effect=[{"sha": sha}, [published]]), patch.object(subprocess, "run") as upload:
            self.assertEqual(release.publish(*args), "url")
            upload.assert_not_called()
        with patch.object(release, "api", side_effect=[{"sha": sha}, [draft], draft]), patch.object(subprocess, "run"):
            with self.assertRaisesRegex(ValueError, "missing"):
                release.publish(*args)
        with patch.object(release, "api", side_effect=[{"sha": sha}, [dict(complete, body="someone else's")]]):
            with self.assertRaisesRegex(ValueError, "unrelated"):
                release.publish(*args)
        with self.assertRaisesRegex(ValueError, "Conflicting"):
            release.check_assets(complete, {"file": "other"})

    def test_reject_stale_packages_and_wrong_arch_before_staging(self):
        target = ("Darwin", "arm64")
        name, = self.packages(target)
        with self.assertRaisesRegex(ValueError, "platform"):
            ci.collect(self.root, ("Darwin", "x86_64"), self.dest)
        (self.build / name).write_bytes(b"replaced")
        with self.assertRaisesRegex(ValueError, "manifest"):
            ci.collect(self.root, target, self.dest)
        self.packages(target)
        (self.root / "package.lock").write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "manifest"):
            ci.collect(self.root, target, self.dest)
        self.assertFalse(self.dest.exists())


if __name__ == "__main__":
    unittest.main()
