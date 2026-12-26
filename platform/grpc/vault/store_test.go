package vault

import (
	"bytes"
	"crypto/rand"
	"encoding/base64"
	"os"
	"path/filepath"
	"testing"
)

func sample() string       { return base64.RawURLEncoding.EncodeToString(cryptorandom()) }
func cryptorandom() []byte { b := make([]byte, 27); rand.Read(b); return b }
func TestVault(t *testing.T) {
	dir := t.TempDir()
	file := filepath.Join(dir, "合成测试.kdbx")
	pass, val := sample(), sample()
	b, err := load(file, pass, true)
	if err != nil {
		t.Fatal("create", err)
	}
	r, err := b.act(Request{Op: secretSet, Revision: b.revision, Value: val, Name: "测试"}, true)
	if err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(file)
	if err != nil || bytes.Contains(data, []byte(val)) || bytes.Contains(data, []byte(pass)) {
		t.Fatal("plaintext")
	}
	if _, err = load(file, sample(), false); err == nil {
		t.Fatal("wrong password accepted")
	}
	reopened, err := load(file, pass, false)
	if err != nil {
		t.Fatal(err)
	}
	got, err := reopened.act(Request{Op: secretGet, ID: r.ID}, true)
	if err != nil || got.Value != val {
		t.Fatal("missing")
	}
	_, err = b.act(Request{Op: secretSet, Revision: b.revision, Value: sample(), ID: r.ID}, true)
	if err != nil {
		t.Fatal(err)
	}
	if _, err = reopened.act(Request{Op: secretSet, Revision: r.Revision, ID: r.ID, Value: sample()}, true); err != errConflict {
		t.Fatal("stale write", err)
	}
	bak, err := os.ReadFile(file + ".bak")
	if err != nil || !bytes.Equal(bak, data) {
		t.Fatal("backup")
	}
	data[len(data)-64] ^= 1
	if _, err = decode(data, b.credentials); err == nil {
		t.Fatal("damaged data decoded")
	}
}
