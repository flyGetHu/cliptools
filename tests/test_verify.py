"""Test the acceptance driver without running other OSes or using real accounts."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import verify


class VerificationTest(unittest.TestCase):
    def test_temporary_account_and_private_configuration(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {
            "CLIPTOOLS_DATA_DIR": "existing", "XDG_CONFIG_HOME": "existing",
            "CLIPTOOLS_VAULT_TOKEN": "synthetic", "PYTHONOPTIMIZE": "1",
        }):
            root = Path(tmp).resolve()
            env = verify.isolated_env(root, "Linux")
            for key in ("CLIPTOOLS_DATA_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "CODEX_HOME"):
                self.assertEqual(Path(env[key]).parent, root)
                self.assertTrue(Path(env[key]).is_dir())
            self.assertNotIn("CLIPTOOLS_VAULT_TOKEN", env)
            self.assertNotIn("PYTHONOPTIMIZE", env)
            self.assertEqual(os.environ["XDG_CONFIG_HOME"], "existing")

    def test_platform_checks_are_not_substitutes(self):
        for system in ("Darwin", "Linux", "Windows"):
            shared = list(verify.commands(system, True))
            desktop = list(verify.commands(system, False))
            self.assertIn([sys.executable, "tests/test_build.py"], shared)
            self.assertIn([sys.executable, "tests/grpc_frames.py"], shared)
            self.assertIn([sys.executable, "tests/grpc_frames.py"], desktop)
            self.assertEqual("tests/linux/adapter.py" in sum(shared, []), system == "Linux")
            self.assertNotIn("tests/linux/window.py", sum(shared, []))
            self.assertNotIn("tests/windows/portable.py", sum(shared, []))
            if system != "Darwin":
                self.assertIn([sys.executable, "scripts/build.py", "check"], desktop)
            self.assertEqual(shared[0], ["blood", "pkg", "fetch", "--frozen"])
            self.assertNotIn("package.cmd", sum(shared, []))
            self.assertNotIn("scripts/linux.py", sum(shared, []))
            if system == "Darwin":
                self.assertEqual(shared[-1], ["bash", "tests/macos/run.sh", "--shared"])
                self.assertEqual(desktop[-1], ["bash", "tests/macos/run.sh"])
            elif system == "Windows":
                package = next(step for step in desktop if "package.cmd" in step)
                self.assertEqual(package[-2:], ["-PortableOnly", "-NoBump"])
                self.assertLess(desktop.index(package), desktop.index([sys.executable, "tests/windows/portable.py"]))
            else:
                self.assertIn([sys.executable, "scripts/linux.py", "test", "cliptools"], desktop)
                self.assertIn("tests/linux/build_failure.py", sum(desktop, []))
                self.assertIn("tests/linux/editor.py", sum(desktop, []))
                self.assertIn("tests/linux/window.py", sum(desktop, []))
                self.assertGreater(desktop.index([sys.executable, "scripts/linux.py"]), desktop.index(["blood", "check"]))
                self.assertEqual(desktop.count(["blood", "check"]), 2)
                self.assertIn(["blood", "test"], shared)

    def test_failure_stops_later_checks_and_cleans_up(self):
        with patch.object(sys, "argv", ["verify.py"]), patch.object(verify.platform, "system", return_value="Linux"), \
             patch.object(verify.subprocess, "run", side_effect=subprocess.CalledProcessError(1, "test")) as run, \
             patch("builtins.print"):
            self.assertEqual(verify.main(), 1)
            run.assert_called_once()
            self.assertFalse(Path(run.call_args.kwargs["env"]["CLIPTOOLS_DATA_DIR"]).exists())


if __name__ == "__main__":
    unittest.main()
