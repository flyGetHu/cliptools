"""Exercise publication with a disposable source checkout and Codex home."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class SyncTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        self.home = root / "codex home"
        self.output = self.home / "skills"
        self.script = root / "scripts/sync_skills.py"
        self.script.parent.mkdir()
        shutil.copyfile(ROOT / "scripts/sync_skills.py", self.script)
        self.source = root / "skills"
        shutil.copytree(ROOT / "skills", self.source)

    def invoke(self, *args, status=0):
        result = subprocess.run(
            [sys.executable, self.script, *args],
            cwd=self.script.parent,
            env={**os.environ, "CODEX_HOME": str(self.home)},
            capture_output=True,
            check=False,
        )
        self.assertEqual(result.returncode, status, result.stderr)

    def test_install_change_and_recheck(self):
        self.invoke("--check", status=1)
        self.assertFalse(self.output.exists())
        self.invoke()
        self.invoke("--check")
        self.assertEqual(
            sorted(p.name for p in self.output.iterdir() if p.is_dir()),
            ["cliptools-http"],
        )
        doc = "cliptools-http/SKILL.md"
        target = self.output / doc
        prior = target.stat().st_mtime_ns
        self.invoke()
        self.assertEqual(target.stat().st_mtime_ns, prior)
        changed = target.read_bytes() + b"\nNew example\n"
        (self.source / doc).write_bytes(changed)
        self.invoke("--check", status=1)
        self.assertNotEqual(target.read_bytes(), changed)
        self.invoke()
        self.assertEqual(target.read_bytes(), changed)
        self.invoke("--check")

    def test_upgrade_keeps_retired_skill_files(self):
        old = self.output / "cliptools-vault/SKILL.md"
        old.parent.mkdir(parents=True)
        old.write_bytes(b"local edits")
        (self.output / ".cliptools-skills.json").write_text('{"cliptools-vault": {}}')
        self.invoke()
        self.invoke("--check")
        self.assertEqual(old.read_bytes(), b"local edits")

    def test_conflict_protects_both_files(self):
        self.invoke()
        doc = "cliptools-http/SKILL.md"
        original = (self.output / doc).read_bytes()
        (self.source / doc).write_bytes(original + b"\nNew example\n")
        other = self.output / "cliptools-http/agents/openai.yaml"
        other.write_bytes(b"Other owner's work")
        self.invoke(status=2)
        self.assertEqual((self.output / doc).read_bytes(), original)
        self.assertEqual(other.read_bytes(), b"Other owner's work")

    def test_missing_description_blocks_publication(self):
        doc = self.source / "cliptools-http/SKILL.md"
        doc.write_bytes(doc.read_bytes().replace(b"description:", b"omitted:"))
        self.invoke(status=2)
        self.assertFalse(self.output.exists())

    def test_unreviewed_file_not_published(self):
        (self.source / "cliptools-http/.env").write_bytes(b"")
        self.invoke(status=2)
        self.assertFalse(self.output.exists())

    def test_destination_link_not_followed(self):
        self.output.mkdir(parents=True)
        try:
            (self.output / "cliptools-http").symlink_to(
                self.script.parent, target_is_directory=True
            )
        except OSError:
            self.skipTest("Creating symlinks is not permitted on this system")
        self.invoke(status=2)
        self.assertFalse((self.script.parent / "SKILL.md").exists())


if __name__ == "__main__":
    unittest.main()
