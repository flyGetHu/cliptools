"""Exercise the Windows source selection and build driver without a Windows SDK."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from scripts import artifacts, native_workspace, windows


class NativeWorkspaceTest(unittest.TestCase):
    def test_requires_the_reviewed_upstream(self):
        lock = (ROOT / "package.lock").read_text()
        for invalid in (lock.replace(native_workspace.BLOOD_COMMIT, "0" * 40, 1),
                        lock.replace("github.com/anomalyco", "example.invalid/unknown", 1)):
            with self.assertRaisesRegex(SystemExit, "Unreviewed"):
                native_workspace.locked_paths(invalid)

    def test_windows_inputs_and_cache_integrity(self):
        cache = native_workspace.package_cache()
        locked = native_workspace.locked_paths((ROOT / "package.lock").read_text())

        def snapshot():
            return {p: artifacts.digest(p) for digest, _ in locked
                    for p in (cache / digest).rglob("*") if p.is_file()}

        before = snapshot()
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            native_workspace.prepare(work, "win")
            app = work / "cliptools"
            self.assertFalse((app / "platform/linux").exists())
            self.assertTrue((app / "platform/win/win_panel.c").is_file())
            self.assertTrue((app / "platform/update_channel.h").is_file())
            self.assertIn(f'#define CT_APP_VERSION "{artifacts.version(ROOT)}"',
                          (app / "platform/update.h").read_text())
            self.assertIn('#define CT_APP_VERSION ""', (ROOT / "platform/update.h").read_text())
            self.assertNotIn("-DCT_GTK", (app / "package.blood").read_text())
            self.assertNotIn("source: .Blood", (app / "package.blood").read_text())
            self.assertEqual((work / "workspace.blood").read_text().count("toolchain:"), 1)
            for digest, relative in locked:
                for src in (cache / digest / "win").glob("*"):
                    if src.is_file():
                        self.assertEqual(artifacts.digest(work / relative / "win" / src.name), before[src])
            self.assertTrue((work / "pkg/ui/desktop/win/desktop_win.c").is_file())
        self.assertEqual(before, snapshot())

    @patch.object(native_workspace, "prepare")
    @patch.object(subprocess, "run")
    def test_probe_before_full_tests_and_keep_symbols(self, command, prepare):
        work = Path("workspace")
        windows.run(work)
        probe, full = command.call_args_list
        self.assertIn("-k", probe.args[0])
        self.assertEqual(full.args[0], ["blood", "test", "cliptools", "--fail-fast"])
        command.reset_mock()
        output = Path("stage/cliptools.exe")
        windows.run(work, output)
        command.assert_called_once_with(["blood", "build", "cliptools.main", "--symbols", "-o", output],
                                        cwd=work, check=True)
        prepare.assert_called_with(work, "win")
        command.reset_mock()
        command.side_effect = subprocess.CalledProcessError(2, "blood")
        with self.assertRaises(subprocess.CalledProcessError):
            windows.run(work)
        command.assert_called_once()


if __name__ == "__main__":
    unittest.main()
