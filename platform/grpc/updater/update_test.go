package updater

import (
	"bytes"
	"crypto/sha256"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

type transport func(req *http.Request) (*http.Response, error)

func (f transport) RoundTrip(req *http.Request) (*http.Response, error) { return f(req) }

func TestStableOnly(t *testing.T) {
	a := asset{Name: "cliptools-0.2.40" + suffix, State: "uploaded", Size: 3, Digest: "sha256:" + strings.Repeat("a", 64)}
	r := release{Tag: "v0.2.40", Assets: []asset{a}}
	for _, v := range []string{"0.2.9", "0.2.39"} {
		if got, err := r.selectAsset(v); err != nil || got != a {
			t.Fatal(got, err)
		}
	}
	for _, v := range []string{"0.2.40", "0.3.0", "1.0.0"} {
		if got, err := r.selectAsset(v); err != nil || got.Name != "" {
			t.Fatal(got, err)
		}
	}
	bad := []release{{Draft: true}, {Prerelease: true}, {Assets: []asset{a, a}}, {Assets: []asset{{Name: a.Name, Size: 3, State: "uploaded"}}}}
	for _, x := range bad {
		x.Tag = r.Tag
		if x.Assets == nil {
			x.Assets = r.Assets
		}
		if _, err := x.selectAsset("0.2.39"); err == nil {
			t.Fatal(x)
		}
	}
	for _, v := range []string{"0.2.40", "v0.2.040", "v0.2.40-rc1", "v3.2.1/../", "v65536.0.0"} {
		r.Tag = v
		if _, err := r.selectAsset("0.2.39"); err == nil {
			t.Fatal(v)
		}
	}
}

func TestVerifiedDownload(t *testing.T) {
	name := "cliptools-0.2.40" + suffix
	digest := fmt.Sprintf("sha256:%x", sha256.Sum256([]byte("new")))
	for _, data := range []string{"new", "old", "ne", "new!"} {
		client := &http.Client{Transport: transport(func(req *http.Request) (*http.Response, error) {
			body := data
			switch req.URL.String() {
			case latest:
				body = fmt.Sprintf(`{"tag_name":"v0.2.40","assets":[{"state":"uploaded","size":3,"name":%q,"digest":%q}]}`, name, digest)
			case downloads + "v0.2.40/" + name:
			default:
				t.Fatal(req.URL)
			}
			return &http.Response{StatusCode: 200, Body: io.NopCloser(strings.NewReader(body))}, nil
		})}
		r, err := fetch(client)
		if err != nil {
			t.Fatal(err)
		}
		a, err := r.selectAsset("0.2.39")
		if err != nil {
			t.Fatal(err)
		}
		err = download(client, r.Tag, a, filepath.Join(t.TempDir(), name))
		if (err == nil) != (data == "new") {
			t.Fatal(data, err)
		}
	}
	via, _ := http.NewRequest("GET", downloads, nil)
	for _, url := range []string{"http://release-assets.githubusercontent.com/x", "https://github.com.example.net/x", "https://127.0.0.1"} {
		req, _ := http.NewRequest("GET", url, nil)
		if redirect(req, []*http.Request{via}) == nil {
			t.Fatal(url)
		}
	}
}

func TestExplicitHandoff(t *testing.T) {
	for _, ack := range []string{"", "N", "Y"} {
		var out bytes.Buffer
		if handoff(strings.NewReader(ack), &out) != (ack == "Y") || out.String() != "R" {
			t.Fatal(ack)
		}
	}
}

func TestRollback(t *testing.T) {
	for _, fail := range []bool{true, false} {
		dir := t.TempDir()
		stage := filepath.Join(dir, "stage")
		if err := os.Mkdir(stage, 0700); err != nil {
			t.Fatal(err)
		}
		app := filepath.Join(dir, "cliptools")
		for _, name := range []string{"cliptools", "cliptools.exe", "cliptools-grpc", "cliptools.app"} {
			for path, data := range map[string]string{dir: "old", stage: "new"} {
				if err := os.WriteFile(filepath.Join(path, name), []byte(data), 0700); err != nil {
					t.Fatal(err)
				}
			}
		}
		app = platformTestApp(app)
		err := install(app, stage, func() error {
			if fail {
				return invalid
			}
			return nil
		})
		if (err != nil) != fail {
			t.Fatal(err)
		}
		want := "new"
		if fail {
			want = "old"
		}
		data, e := os.ReadFile(app)
		if e != nil || string(data) != want {
			t.Fatal(string(data), e)
		}
	}
}
func platformTestApp(path string) string {
	switch runtime.GOOS {
	case "darwin":
		return path + ".app"
	case "windows":
		return path + ".exe"
	}
	return path
}
