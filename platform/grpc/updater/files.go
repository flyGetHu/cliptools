//go:build !darwin

package updater

import (
	"io"
	"os"
	"path/filepath"
)

func executable(app string) string { return app }

func unpack(r io.Reader, size int64, dest string) error {
	if size <= 0 || size > maxSize {
		return invalid
	}
	f, err := os.OpenFile(dest, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0755)
	if err != nil {
		return err
	}
	n, err := io.Copy(f, io.LimitReader(r, size+1))
	if err == nil {
		err = f.Sync()
	}
	closed := f.Close()
	if err != nil || closed != nil || size != n {
		return invalid
	}
	return nil
}

// Keep hard links to the originals until the replacement has started.
// Never move or remove unrelated files in the install directory.
func install(app, stage string, launch func() error) error {
	dir := filepath.Dir(app)
	for _, name := range components {
		src := filepath.Join(dir, name)
		st, err := os.Lstat(src)
		if err != nil || !st.Mode().IsRegular() {
			return invalid
		}
		if err = os.Link(src, filepath.Join(stage, name+".old")); err != nil {
			return err
		}
	}
	var changed []string
	var err error
	for _, name := range components {
		err = os.Rename(filepath.Join(stage, name), filepath.Join(dir, name))
		if err != nil {
			break
		}
		changed = append(changed, name)
	}
	if err == nil {
		err = launch()
	}
	if err != nil {
		for _, name := range changed {
			if os.Rename(filepath.Join(stage, name+".old"), filepath.Join(dir, name)) != nil {
				// Preserve the backup outside the disposable staging path.
				os.Rename(stage, stage+".recovery")
				return err
			}
		}
	}
	return err
}
