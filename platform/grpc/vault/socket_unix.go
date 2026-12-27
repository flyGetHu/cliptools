//go:build darwin || linux

package vault

import (
	"net"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"time"
)

func listenLocal() (net.Listener, func(), error) {
	dir, err := os.MkdirTemp("/tmp", ".cliptools-vault-")
	if err != nil {
		return nil, nil, err
	}
	l, err := net.Listen("unix", filepath.Join(dir, "rpc"))
	if err != nil {
		os.Remove(dir)
		return nil, nil, err
	}
	return l, func() { l.Close(); os.Remove(dir) }, nil
}
func dialLocal(path string) (net.Conn, error) {
	dir := filepath.Dir(path)
	info, err := os.Lstat(dir)
	if err != nil || !strings.HasPrefix(path, "/tmp/.cliptools-vault-") || path != filepath.Clean(path) || filepath.Base(path) != "rpc" || !info.IsDir() || info.Mode().Perm() != 0700 || info.Sys().(*syscall.Stat_t).Uid != uint32(os.Getuid()) {
		return nil, errDenied
	}
	return net.DialTimeout("unix", path, 2*time.Second)
}
