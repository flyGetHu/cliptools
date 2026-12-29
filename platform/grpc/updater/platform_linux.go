package updater

import (
	"archive/tar"
	"compress/gzip"
	"io"
	"os"
	"path/filepath"
	"strconv"
)

const suffix = "-linux-x86_64.tar.gz"

var components = []string{"cliptools-grpc", "cliptools"}

func parentApp(pid int) (string, error) {
	helper, err := os.Executable()
	if err != nil || filepath.Base(helper) != "cliptools-grpc" {
		return "", invalid
	}
	app := filepath.Join(filepath.Dir(helper), "cliptools")
	actual, err := os.Readlink("/proc/" + strconv.Itoa(pid) + "/exe")
	if err != nil || actual != app {
		return "", invalid
	}
	return app, nil
}

func prepare(file, stage, app string) error {
	f, err := os.Open(file)
	if err != nil {
		return err
	}
	defer f.Close()
	z, err := gzip.NewReader(f)
	if err != nil {
		return err
	}
	defer z.Close()
	archive := tar.NewReader(io.LimitReader(z, 2*maxSize))
	count := 0
	for {
		h, e := archive.Next()
		if e == io.EOF {
			break
		}
		if e != nil {
			return e
		}
		for _, name := range components {
			if h.Name != "cliptools/"+name {
				continue
			}
			if h.Typeflag != tar.TypeReg || unpack(archive, h.Size, filepath.Join(stage, name)) != nil {
				return invalid
			}
			count++
		}
	}
	if count != len(components) {
		return invalid
	}
	return nil
}
