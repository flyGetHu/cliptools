// Package updater serves only the desktop parent. No URL, destination or
// command is accepted from the user, a release description, or an archive.
package updater

import (
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"github.com/gofrs/flock"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

var Version string // supplied by the distribution build
const latest = "https://api.github.com/repos/flyGetHu/cliptools/releases/latest"
const downloads = "https://github.com/flyGetHu/cliptools/releases/download/"
const maxSize = 256 << 20

var invalid = errors.New("invalid desktop release")

type asset struct {
	Name, Digest, State string
	Size                int64
}
type release struct {
	Tag               string `json:"tag_name"`
	Draft, Prerelease bool
	Assets            []asset
}

func number(v string) (uint64, bool) {
	parts := strings.Split(v, ".")
	if len(parts) != 3 {
		return 0, false
	}
	var value uint64
	for _, p := range parts {
		n, e := strconv.ParseUint(p, 10, 16)
		if e != nil || strconv.FormatUint(n, 10) != p {
			return 0, false
		}
		value = value<<16 | n
	}
	return value, true
}

func (r release) selectAsset(current string) (asset, error) {
	v, ok := strings.CutPrefix(r.Tag, "v")
	old, valid := number(current)
	next, canonical := number(v)
	if !ok || !valid || !canonical || r.Draft || r.Prerelease {
		return asset{}, invalid
	}
	if next <= old {
		return asset{}, nil
	}
	var found asset
	for _, a := range r.Assets {
		if a.Name != "cliptools-"+v+suffix {
			continue
		}
		if found.Name != "" || a.State != "uploaded" || a.Size <= 0 || a.Size > maxSize || len(a.Digest) != 71 || !strings.HasPrefix(a.Digest, "sha256:") {
			return asset{}, invalid
		}
		found = a
	}
	if found.Name == "" {
		return asset{}, invalid
	}
	return found, nil
}

func get(client *http.Client, url string) (io.ReadCloser, error) {
	res, err := client.Get(url)
	if err != nil {
		return nil, err
	}
	if res.StatusCode != 200 {
		res.Body.Close()
		return nil, invalid
	}
	return res.Body, nil
}

func fetch(client *http.Client) (release, error) {
	var r release
	body, err := get(client, latest)
	if err != nil {
		return r, err
	}
	defer body.Close()
	data, err := io.ReadAll(io.LimitReader(body, 1<<20+1))
	if err != nil || len(data) > 1<<20 {
		return r, invalid
	}
	err = json.Unmarshal(data, &r)
	return r, err
}

func download(client *http.Client, tag string, a asset, path string) error {
	body, err := get(client, downloads+tag+"/"+a.Name)
	if err != nil {
		return err
	}
	defer body.Close()
	file, err := os.OpenFile(path, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
	if err != nil {
		return err
	}
	hash := sha256.New()
	n, err := io.Copy(io.MultiWriter(file, hash), io.LimitReader(body, a.Size+1))
	closeErr := file.Close()
	if err != nil || closeErr != nil || n != a.Size || fmt.Sprintf("sha256:%x", hash.Sum(nil)) != a.Digest {
		return invalid
	}
	return nil
}

func redirect(req *http.Request, via []*http.Request) error {
	if len(via) > 3 || via[0].URL.String() == latest || req.URL.Scheme != "https" || req.URL.User != nil {
		return invalid
	}
	switch req.URL.Host {
	case "release-assets.githubusercontent.com", "objects.githubusercontent.com":
		return nil
	}
	return invalid
}

// The client acknowledges only after its normal draft and shutdown checks.
// An EOF, timeout or crash must never authorize a replacement.
func handoff(input io.Reader, output io.Writer) bool {
	if _, err := output.Write([]byte{'R'}); err != nil {
		return false
	}
	var ack [1]byte
	_, err := io.ReadFull(input, ack[:])
	return err == nil && ack[0] == 'Y'
}

func Run() int {
	if _, ok := number(Version); !ok {
		return 1
	}
	pid := os.Getppid()
	app, err := parentApp(pid)
	if err != nil {
		return 1
	}
	client := &http.Client{Timeout: 3 * time.Minute, CheckRedirect: redirect}
	r, err := fetch(client)
	if err != nil {
		return 1
	}
	a, err := r.selectAsset(Version)
	if err != nil {
		return 1
	}
	if a.Name == "" {
		return 0
	}
	dir := filepath.Dir(app)
	lock := flock.New(filepath.Join(dir, ".cliptools-update.lock"))
	ok, err := lock.TryLock()
	if err != nil || !ok {
		return 1
	}
	defer lock.Unlock()
	original, err := os.Lstat(app)
	if err != nil || original.Mode()&os.ModeSymlink != 0 {
		return 1
	}
	stage, err := os.MkdirTemp(dir, ".cliptools-stage-")
	if err != nil {
		return 1
	}
	defer os.RemoveAll(stage)
	file := filepath.Join(stage, a.Name)
	if download(client, r.Tag, a, file) != nil || prepare(file, stage, app) != nil {
		return 1
	}
	if !handoff(os.Stdin, os.Stdout) || !waitParent(pid) {
		return 1
	}
	current, err := os.Lstat(app)
	if err != nil || !os.SameFile(original, current) {
		return 1
	}
	launch := func() error {
		cmd := exec.Command(executable(app))
		cmd.Dir = dir
		return cmd.Start()
	}
	if err = install(app, stage, launch); err != nil {
		return 1
	}
	return 0
}
