//go:build !windows

package updater

import (
	"os"
	"time"
)

func waitParent(pid int) bool {
	for i := 0; i < 600; i++ {
		if os.Getppid() != pid {
			return true
		}
		time.Sleep(50 * time.Millisecond)
	}
	return false
}
