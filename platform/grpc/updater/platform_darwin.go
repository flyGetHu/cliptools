package updater

import (
	"context"
	"golang.org/x/sys/unix"
	"os"
	"os/exec"
	"path/filepath"
	"time"
)

const suffix = "-macos.dmg"

func parentApp(pid int) (string, error) {
	path, err := os.Executable()
	if err != nil {
		return "", err
	}
	app := filepath.Clean(filepath.Join(filepath.Dir(path), "../.."))
	if filepath.Base(app) != "cliptools.app" || path != filepath.Join(app, "Contents/Helpers/cliptools-grpc") {
		return "", invalid
	}
	return app, nil
}

func executable(app string) string { return filepath.Join(app, "Contents/MacOS/cliptools") }

func command(name string, args ...string) error {
	ctx, cancel := context.WithTimeout(context.Background(), 90*time.Second)
	defer cancel()
	return exec.CommandContext(ctx, "/usr/bin/"+name, args...).Run()
}

func prepare(file, stage, app string) error {
	mount := filepath.Join(stage, "disk")
	if err := os.Mkdir(mount, 0700); err != nil {
		return err
	}
	if err := command("hdiutil", "attach", "-readonly", "-nobrowse", "-noautoopen", "-mountpoint", mount, file); err != nil {
		return err
	}
	dst := filepath.Join(stage, "cliptools.app")
	err := command("ditto", filepath.Join(mount, "cliptools.app"), dst)
	if command("hdiutil", "detach", mount) != nil || err != nil {
		return invalid
	}
	return command("codesign", "--verify", "--strict", "--deep", dst)
}

func install(app, stage string, launch func() error) error {
	src := filepath.Join(stage, "cliptools.app")
	if err := unix.RenamexNp(src, app, unix.RENAME_SWAP); err != nil {
		return err
	}
	if err := launch(); err != nil {
		if unix.RenamexNp(src, app, unix.RENAME_SWAP) != nil {
			os.Rename(stage, stage+".recovery")
		}
		return err
	}
	return nil
}
