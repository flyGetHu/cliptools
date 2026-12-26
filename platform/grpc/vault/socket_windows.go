package vault

import (
	"crypto/rand"
	"net"
	"strings"
	"time"

	"github.com/Microsoft/go-winio"
	"golang.org/x/sys/windows"
)

const pipePrefix = `\\.\pipe\cliptools-vault-`

func listenLocal() (net.Listener, func(), error) {
	user, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return nil, nil, err
	}
	acl := "D:P(A;;GA;;;" + user.User.Sid.String() + ")"
	l, err := winio.ListenPipe(pipePrefix+rand.Text(), &winio.PipeConfig{SecurityDescriptor: acl})
	if err != nil {
		return nil, nil, err
	}
	return l, func() { l.Close() }, nil
}
func dialLocal(path string) (net.Conn, error) {
	if !strings.HasPrefix(path, pipePrefix) || strings.ContainsAny(strings.TrimPrefix(path, pipePrefix), `\/:`) {
		return nil, errDenied
	}
	timeout := 2 * time.Second
	return winio.DialPipe(path, &timeout)
}
