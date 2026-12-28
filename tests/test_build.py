"""Exercise the real staging, reuse and rollback code with synthetic native tools."""
from contextlib import ExitStack
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import artifacts, build


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    path.chmod(0o700)


class MacSigningTest(unittest.TestCase):
    def test_explicit_signing_never_falls_back_to_ad_hoc(self):
        identity = "AB" * 20
        with patch.dict(os.environ, {}, clear=True), patch.object(build, "run") as run, patch.object(build, "output") as output:
            self.assertEqual(build.mac_sign_identity(), "-")
            for invalid in ("", "-", "Developer ID Application", identity[:-1]):
                os.environ["CLIPTOOLS_MAC_SIGN_IDENTITY"] = invalid
                with self.assertRaises(ValueError):
                    build.mac_sign_identity()
            os.environ["CLIPTOOLS_MAC_SIGN_IDENTITY"] = identity.lower()
            self.assertEqual(build.mac_sign_identity(), identity)
            app = Path("stage with spaces/cliptools.app")
            for bad in ("", f'1) {identity} "Apple Development: Test"', '1) ' + 'CC'*20 + ' "Developer ID Application: Other"'):
                output.return_value = bad
                with self.assertRaises(ValueError):
                    build.sign_mac_app(app, identity)
            run.assert_not_called()
            os.environ["CLIPTOOLS_MAC_KEYCHAIN"] = "temporary.keychain-db"
            output.return_value = f'  1) {identity} "Developer ID Application: Test (AB12345678)"'
            build.sign_mac_app(app, identity)
            output.assert_called_with("security", "find-identity", "-v", "-p", "codesigning", "temporary.keychain-db")
            self.assertEqual([c.args[-1] for c in run.call_args_list], [app / "Contents/Helpers/cliptools-grpc", app])
            for call in run.call_args_list:
                self.assertEqual(call.args[:-1], ("codesign", "--force", "--sign", identity, "--options",
                                                 "runtime", "--timestamp", "--keychain", "temporary.keychain-db"))


class BuildTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="build test "))).resolve()
        self.out = self.root / "build"
        self.package = self.root / "package.blood"
        write(self.package, b'Package {\r\n    version: "0.2.29"\r\n}\r\n')
        for name in ["package.lock", "main.blood", "platform/grpc/go.mod", "platform/grpc/go.sum", "installer/a.iss"]:
            write(self.root / name, name.encode())
        self.host = artifacts.target("Windows", "cliptools.exe", ["cliptools.main"])
        self.tools = {"blood": "test", "go": "test"}
        self.failure = None
        self.generation = b"first"
        self.calls = []
        stack.enter_context(patch.object(build, "ROOT", self.root))
        stack.enter_context(patch.object(build, "toolchain", return_value=self.tools))
        stack.enter_context(patch.object(build, "build_helper", self.helper))
        stack.enter_context(patch.object(build, "run", self.compiler))
        stack.enter_context(patch.object(build, "windows_stage", self.native))
        stack.enter_context(patch("builtins.print"))

    def hit(self, step):
        self.calls.append(step)
        if self.failure == step:
            raise RuntimeError(step)

    def helper(self, system, stage):
        write(stage / "cliptools-grpc.exe", b"helper-" + self.generation)
        self.hit("helper")
        write(stage / "grpc-notices.txt", b"licenses")

    def compiler(self, *cmd):
        if cmd[1:3] == ("scripts/windows.py", "build"):
            path = cmd[-1]
            write(path, b"raw-" + self.generation)
            self.hit("main")
            write(path.with_suffix(".pdb"), b"pdb-" + self.generation)

    def native(self, stage, version, mode, build_id):
        if mode == "inject":
            exe = stage / "cliptools.exe"
            write(exe, exe.read_bytes() + build_id.encode() + b"-final")
        elif mode == "installer":
            write(stage / f"cliptools-{version}-setup.exe", b"package-" + self.generation)
        self.hit(mode)

    def snapshot(self):
        return {f.relative_to(self.out): f.read_bytes() for f in self.out.rglob("*") if f.is_file()}

    def verified(self):
        return artifacts.check(self.out, artifacts.source_id(self.root), self.host, self.tools)

    def test_explicit_version_only_preserves_line_endings_and_rejects_invalid_formats(self):
        prior = self.package.read_bytes()
        for value in ("1", "0.0.1.2", "0.2.03", "65536.1.0", "-1.0.0", "0.2.3\n"):
            with self.assertRaises(ValueError):
                artifacts.version(self.root, value)
        with self.assertRaises(OSError), patch.object(os, "replace", side_effect=OSError("read-only")):
            artifacts.version(self.root, "1.2.3")
        self.assertEqual(prior, self.package.read_bytes())
        artifacts.version(self.root, "1.2.3")
        self.assertEqual(self.package.read_bytes(), prior.replace(b"0.2.29", b"1.2.3"))
        self.package.write_bytes(prior + prior)
        with self.assertRaises(ValueError):
            artifacts.version(self.root)

    def test_each_failed_stage_preserves_entire_previous_set_and_version(self):
        prior = self.package.read_bytes()
        build.assemble(self.out, self.host, "installer")
        old = self.snapshot()
        self.generation = b"replacement"
        for failure in ("helper", "main", "inject", "installer"):
            with self.subTest(failure=failure), self.assertRaisesRegex(RuntimeError, failure):
                self.failure = failure
                build.assemble(self.out, self.host, "installer")
            self.assertEqual(prior, self.package.read_bytes())
            self.assertEqual(old, self.snapshot())
            self.verified()

    def test_failed_final_pointer_restores_program_symbols_package_and_previous_pointer(self):
        build.assemble(self.out, self.host, "installer")
        old = self.snapshot()
        self.generation = b"replacement"
        replace = os.replace

        def fail_commit(src, dest):
            if dest == self.out / artifacts.MANIFEST:
                raise PermissionError("commit")
            replace(src, dest)

        with patch.object(os, "replace", fail_commit), self.assertRaisesRegex(PermissionError, "commit"):
            build.assemble(self.out, self.host, "installer")
        self.assertEqual(old, self.snapshot())
        self.verified()

    def test_same_version_other_source_target_tool_or_modified_output_cannot_skip(self):
        meta = build.assemble(self.out, self.host)
        original = (self.out / artifacts.MANIFEST).read_bytes()
        self.calls.clear()
        for path in (self.root / "main.blood", self.root / "package.lock", self.root / "installer/a.iss",
                     self.root / "platform/grpc/go.sum", self.out / "cliptools.exe", self.out / "cliptools-grpc.exe",
                     self.out / "symbols" / meta["build_id"] / "cliptools.pdb",
                     self.out / "sets" / meta["set"] / "grpc-notices.txt"):
            old = path.read_bytes()
            path.write_bytes(old + b"x")
            with self.subTest(path=path), self.assertRaises(ValueError):
                build.assemble(self.out, self.host, "installer", skip=True)
            path.write_bytes(old)
        with self.assertRaises(ValueError):
            build.assemble(self.out, dict(self.host, arch="other"), skip=True)
        with patch.dict(self.tools, go="changed"), self.assertRaises(ValueError):
            build.assemble(self.out, self.host, skip=True)
        self.assertEqual(original, (self.out / artifacts.MANIFEST).read_bytes())
        self.assertFalse(self.calls)

    def test_repackage_uses_final_bytes_with_matching_symbols_and_independent_receipt(self):
        first = build.assemble(self.out, self.host)
        self.calls.clear()
        second = build.assemble(self.out, self.host, "installer", skip=True)
        self.assertEqual(self.calls, ["installer"])
        self.assertEqual(first["build_id"], second["build_id"])
        exe = self.out / "cliptools.exe"
        self.assertTrue(exe.read_bytes().endswith(b"-final"))
        self.assertEqual(second["files"][exe.name], artifacts.digest(exe))
        symbols = self.out / "symbols" / first["build_id"]
        self.assertEqual(exe.read_bytes(), (symbols / exe.name).read_bytes())
        self.assertEqual((symbols / "cliptools.pdb").read_bytes(), b"pdb-first")
        self.verified()
        package = self.out / second["package"]
        self.generation = b"next"
        build.assemble(self.out, self.host)
        self.assertEqual(second, artifacts.check_package(package, artifacts.source_id(self.root)))
        self.assertEqual((symbols / "cliptools.pdb").read_bytes(), b"pdb-first")
        package.write_bytes(b"tampered")
        with self.assertRaises(ValueError):
            artifacts.check_package(package, artifacts.source_id(self.root))

    def test_new_namespace_invalidates_reuse_but_caches_and_outputs_do_not(self):
        source = artifacts.source_id(self.root)
        for name in [".blood/pkgs/unused/main.blood", "build/old/main.blood", ".cache/main.blood"]:
            write(self.root / name, b"ignored")
        self.assertEqual(source, artifacts.source_id(self.root))
        write(self.root / "feature/new/files.blood", b"new code")
        self.assertNotEqual(source, artifacts.source_id(self.root))

    def test_changed_source_during_build_does_not_move_pointer(self):
        build.assemble(self.out, self.host)
        old = self.snapshot()

        def changing_helper(system, stage):
            self.helper(system, stage)
            write(self.root / "ui/added.blood", b"new input")

        with patch.object(build, "build_helper", changing_helper), self.assertRaisesRegex(ValueError, "inputs changed"):
            build.assemble(self.out, self.host)
        self.assertEqual(self.snapshot(), old)

    def test_busy_directory_excludes_second_writer(self):
        with artifacts.workspace(self.out):
            with self.assertRaisesRegex(RuntimeError, "busy"), artifacts.workspace(self.out):
                self.fail("Unexpected concurrent writer")

    def test_mac_bundle_rollback_and_unrelated_app_protection(self):
        old = self.out / "cliptools.app"
        new = self.out / "pending"
        for app, version in [(old, b"old"), (new / old.name, b"new")]:
            write(app / "Contents/MacOS/cliptools", version)
            write(app / "Contents/Info.plist", plistlib.dumps({"CFBundleIdentifier": "com.flygethu.cliptools.native"}))
        with self.assertRaises(FileNotFoundError):
            artifacts.switch(self.out, new, [old.name, "missing.dmg"])
        self.assertEqual((old / "Contents/MacOS/cliptools").read_bytes(), b"old")
        write(old / "Contents/Info.plist", plistlib.dumps({"CFBundleIdentifier": "other"}))
        with self.assertRaises(ValueError):
            artifacts.switch(self.out, new, [old.name])
        self.assertEqual((old / "Contents/MacOS/cliptools").read_bytes(), b"old")

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux /proc/self/exe layout")
    def test_running_linux_binary_keeps_its_own_helper_after_next_build(self):
        host = artifacts.target("Linux", "cliptools", ["cliptools.main"])
        source = artifacts.source_id(self.root)

        def publish(generation):
            with artifacts.workspace(self.out) as tmp:
                stage = tmp / "files"
                for name in build.runtime_names(host):
                    data = generation
                    if name == "cliptools":
                        data = (b'#!/bin/sh\nif [ "$1" = wait ]; then echo ready; read -r line; fi\n'
                                b'cat "${0%/*}/cliptools-grpc"\n')
                    write(stage / name, data)
                artifacts.publish(self.out, stage, source, host, self.tools)
            artifacts.check(self.out, source, host)
            self.assertFalse(any(p.is_symlink() for p in self.out.rglob("*")))

        binary = self.out / "cliptools"
        publish(b"old")
        with subprocess.Popen([binary, "wait"], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as running:
            try:
                self.assertEqual(running.stdout.readline(), b"ready\n")
                publish(b"new")
                self.assertEqual(subprocess.check_output([binary]), b"new")
                self.assertEqual(running.communicate(input=b"\n", timeout=5)[0], b"old")
            finally:
                if running.poll() is None:
                    running.kill()
        self.assertEqual((self.out / "cliptools-grpc").read_bytes(), b"new")
        write(binary, b"unexpected executable")
        with self.assertRaises(ValueError):
            artifacts.check(self.out, source, host)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux legacy build layout")
    def test_failed_legacy_link_migration_restores_links_without_following_them(self):
        self.out.mkdir()
        stage = self.root / "staging"
        target = Path("sets") / ("a" * 32) / "cliptools"
        write(self.out / target, b"original")
        (self.out / "cliptools").symlink_to(target)
        write(stage / "cliptools", b"launcher")
        (self.out / "cliptools-grpc").symlink_to("../main.blood")
        write(stage / "cliptools-grpc", b"new helper")
        with self.assertRaisesRegex(ValueError, "Unexpected output link"):
            artifacts.switch(self.out, stage, ["cliptools", "cliptools-grpc"])
        self.assertEqual(os.readlink(self.out / "cliptools"), str(target))
        self.assertEqual((self.out / target).read_bytes(), b"original")
        self.assertEqual((self.root / "main.blood").read_bytes(), b"main.blood")


if __name__ == "__main__":
    unittest.main()
