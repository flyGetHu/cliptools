"""Fail closed on Linux host drift, without requiring GTK or writing in the package cache."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from scripts import artifacts, linux, native_workspace

LOCK = (ROOT / "package.lock").read_text()


class AdapterTest(unittest.TestCase):
    def test_dependency_drift(self):
        paths = native_workspace.locked_paths(LOCK)
        self.assertEqual(len(paths), 16)
        self.assertTrue({"pkg/html", "pkg/image", "pkg/jsonrpc", "pkg/mcp"} <= {path for _, path in paths})
        block = re.search(r"LockedDep\s*\{[^{}]*\}", LOCK)[0]
        for label, text in [
            ("missing", LOCK.replace(block, "")),
            ("extra", LOCK + block.replace("abi", "unexpected")),
            ("duplicate", LOCK + block),
            ("duplicate field", LOCK.replace('name: "abi"', 'name: "abi"\nname: "abi"')),
            ("wrong path", LOCK.replace("pkg/abi", "pkg/../abi")),
            ("wrong digest", LOCK.replace(paths[0][0], "wrong")),
            ("reused digest", LOCK.replace(paths[0][0], paths[1][0])),
        ]:
            with self.subTest(label), self.assertRaises(SystemExit):
                native_workspace.locked_paths(text)

    def test_replacement_count_checked_before_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fixture.c"
            for contents in ("missing", "marker marker"):
                path.write_text(contents)
                with self.assertRaises(SystemExit):
                    native_workspace.replace(path, "marker", "new")
                self.assertEqual(path.read_text(), contents)
            native_workspace.replace(path, "marker", "new", count=2)
            self.assertEqual(path.read_text(), "new new")

    def test_source_set(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            wanted = {"feature/sub/app.blood", "platform/update_channel.h", "platform/linux/native.c"}
            for name in wanted | {".blood/cache/app.blood", "build/test.blood", "platform/mac/m.m", "feature/x.c"}:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            self.assertEqual({str(p) for p in native_workspace.app_sources(root, "linux")}, wanted)
            (root / "bad.blood").symlink_to("feature/sub/app.blood")
            with self.assertRaises(ValueError):
                list(native_workspace.app_sources(root, "linux"))

    def test_real_host_leaves_locked_packages_unchanged(self):
        pkgs = native_workspace.package_cache()
        locked = [pkgs / digest for digest, _ in native_workspace.locked_paths(LOCK)]

        def snapshot():
            return {p: (p.stat().st_mode, artifacts.digest(p))
                    for base in locked for p in base.rglob("*") if p.is_file()}

        before = snapshot()
        self.assertTrue(before)
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            linux.prepare(work)
            native = work / "pkg/ui/linux"
            for file, marker in (("x11_linux.c", "case 3u: *out = UI_BUTTON_RIGHT"),
                                 ("wayland_linux.c", "case 0x111u: *out = UI_BUTTON_RIGHT"),
                                 ("shell_linux.c", "cliptools_xid(")):
                self.assertIn(marker, (native / file).read_text())
            self.assertNotIn("source: .Blood", (work / "cliptools/package.blood").read_text())
            self.assertIn("-DCT_GTK", (work / "cliptools/package.blood").read_text())
            self.assertNotIn("toolchain:", (work / "cliptools/package.blood").read_text())
            self.assertIn('toolchain: "0.0.28"', (work / "workspace.blood").read_text())
            for rel in native_workspace.app_sources(ROOT, "linux"):
                if rel == Path("platform/update.h"):
                    expected = (ROOT / rel).read_text().replace('#define CT_APP_VERSION ""',
                                                               f'#define CT_APP_VERSION "{artifacts.version(ROOT)}"')
                    self.assertEqual(expected, (work / "cliptools" / rel).read_text())
                elif rel != Path("package.blood"):
                    self.assertEqual((ROOT / rel).read_bytes(), (work / "cliptools" / rel).read_bytes())
        self.assertEqual(before, snapshot())


if __name__ == "__main__":
    unittest.main()
