package vault

import (
	"bytes"
	"maps"
	"os"
	"path/filepath"
	"testing"
)

func TestImportOnlySelectedStaticValue(t *testing.T) {
	root := t.TempDir()
	s, err := newServer(filepath.Join(root, "device"))
	if err != nil {
		t.Fatal(err)
	}
	if _, err = s.local(Request{Op: "create", Value: sample()}); err != nil {
		t.Fatal(err)
	}
	path := filepath.Join(root, "secrets.zsh")
	chosen, skipped := sample(), sample()
	content := []byte("export DB_PASSWORD='" + chosen + "'\nAPI_KEY=" + skipped + "\nBAD=$(echo x)\nDUP=1\nDUP=2\nexport DYN=\"$HOME\"\n")
	if err = os.WriteFile(path, content, 0600); err != nil {
		t.Fatal(err)
	}
	preview, err := s.local(Request{Op: "preview", Path: path})
	if err != nil || len(preview.Items) != 2 || bytes.Contains(marshal(preview), []byte(chosen)) || bytes.Contains(marshal(preview), []byte(skipped)) {
		t.Fatal("preview must only contain metadata for static values")
	}
	request := Request{Op: "import", Variable: "DB_PASSWORD", Revision: preview.Revision}
	if err := os.WriteFile(path, append(content, '\n'), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err = s.local(request); err != errConflict {
		t.Fatal("stale import", err)
	}
	if _, err = s.local(Request{Op: "preview", Path: path}); err != nil {
		t.Fatal(err)
	}
	result, err := s.local(request)
	if err != nil || len(s.book.entries) != 1 || s.book.entries[0].GetPassword() != chosen {
		t.Fatal("selective import", err)
	}
	if _, err = s.local(request); err != errConflict {
		t.Fatal("duplicate save")
	}
	if _, err = s.local(Request{Op: "lock"}); err != nil || s.importFile != nil || s.book != nil {
		t.Fatal("lock")
	}
	if result.ID == "" {
		t.Fatal("missing imported id")
	}
}

func TestFieldBindingsAndRotation(t *testing.T) {
	root, err := localRoot(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	s, err := newServer(filepath.Join(root, "device"))
	if err != nil {
		t.Fatal(err)
	}
	must := func(r Request) Reply {
		t.Helper()
		if s.book != nil {
			r.Revision = s.book.revision
		}
		out, err := s.local(r)
		if err != nil {
			t.Fatal(r.Op, err)
		}
		return out
	}
	key := sample()
	must(Request{Op: "create", Value: key})
	user, first, second, custom := "reader", sample(), sample(), sample()
	id := must(Request{Op: secretSet, Name: "work", User: &user, Value: first}).ID
	must(Request{Op: secretSet, ID: id, Field: "Field.extra", Value: custom})
	must(Request{Op: "map", Project: "shop", Environment: "dev", Path: root})
	binding := Request{Op: secretBind, ID: id, Project: "shop", Environment: "dev"}
	for field, name := range map[string]string{"UserName": "DB_USER", "Password": "DB_PASS", "Field.extra": "EXTRA"} {
		binding.Field, binding.Variable = field, name
		must(binding)
	}
	for _, name := range []string{"db_pass", "CLIPTOOLS_VAULT_TOKEN", "NODE_OPTIONS", "PATH", "BASH_ENV", "BAD-NAME"} {
		binding.Field, binding.Variable, binding.Revision = "Password", name, s.book.revision
		if _, err := s.local(binding); err == nil {
			t.Fatal("unsafe or conflicting binding accepted")
		}
	}
	check := func(want string) {
		t.Helper()
		d, err := s.remote(envelope{Request: Request{Op: cliOp, Path: root}})
		if err != nil || !maps.Equal(d.Variables, map[string]string{"DB_USER": user, "DB_PASS": want, "EXTRA": custom}) {
			t.Fatal("wrong environment", err)
		}
	}
	check(first)
	must(Request{Op: secretSet, ID: id, Value: second})
	must(Request{Op: "lock"})
	must(Request{Op: "unlock", Value: key})
	check(second)
	must(Request{Op: "unmap", Path: root})
	if _, err := s.remote(envelope{Request: Request{Op: cliOp, Path: root}}); err == nil {
		t.Fatal("removed path accepted")
	}
}
