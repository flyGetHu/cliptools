package updater

import (
	"archive/zip"
	"golang.org/x/sys/windows"
	"path/filepath"
)

const suffix = "-windows-x64.zip"

var components = []string{"cliptools.exe"}

func parentApp(pid int) (string, error) {
	h, err := windows.OpenProcess(windows.PROCESS_QUERY_LIMITED_INFORMATION, false, uint32(pid))
	if err != nil {
		return "", err
	}
	defer windows.CloseHandle(h)
	buf := make([]uint16, 32768)
	n := uint32(len(buf))
	if windows.QueryFullProcessImageName(h, 0, &buf[0], &n) != nil {
		return "", invalid
	}
	app := windows.UTF16ToString(buf[:n])
	if filepath.Base(app) != "cliptools.exe" {
		return "", invalid
	}
	return app, nil
}

func waitParent(pid int) bool {
	h, err := windows.OpenProcess(windows.SYNCHRONIZE, false, uint32(pid))
	if err == windows.ERROR_INVALID_PARAMETER {
		return true
	}
	if err != nil {
		return false
	}
	defer windows.CloseHandle(h)
	status, err := windows.WaitForSingleObject(h, 30000)
	return err == nil && status == windows.WAIT_OBJECT_0
}

func prepare(file, stage, app string) error {
	archive, err := zip.OpenReader(file)
	if err != nil {
		return err
	}
	defer archive.Close()
	found := false
	for _, f := range archive.File {
		if f.Name != "cliptools.exe" {
			continue
		}
		if found || !f.Mode().IsRegular() {
			return invalid
		}
		r, err := f.Open()
		if err != nil {
			return err
		}
		err = unpack(r, int64(f.UncompressedSize64), filepath.Join(stage, f.Name))
		r.Close()
		if err != nil {
			return err
		}
		found = true
	}
	if !found {
		return invalid
	}
	return nil
}
