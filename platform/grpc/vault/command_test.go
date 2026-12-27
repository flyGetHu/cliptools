package vault

import (
	"bytes"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

// A real child, with synthetic values only. Test by exit status, never by logging the value.
func TestMappedChild(t *testing.T) {
	if os.Getenv("CLIPTOOLS_TEST_COMMAND_CHILD") != "yes" {
		return
	}
	if os.Getenv("STAGE_EXAMPLE") != "fixture-value" || os.Getenv("PARENT_EXAMPLE") != "present" {
		os.Exit(20)
	}
	if _, ok := os.LookupEnv(envToken); ok {
		os.Exit(21)
	}
	os.Exit(17)
}

func TestProjectCommandBoundary(t *testing.T) {
	root := t.TempDir()
	project := filepath.Join(root, "demo with spaces")
	subdir := filepath.Join(project, "nested")
	if err := os.MkdirAll(subdir, 0700); err != nil {
		t.Fatal(err)
	}
	h := startHost(t, filepath.Join(root, "isolated"))
	book := h.owner(Request{Op: "create", Value: sample()})
	saved := h.owner(Request{Op: secretSet, Name: "fixture", Value: "fixture-value", Revision: book.Revision})
	bound := h.owner(Request{Op: secretBind, ID: saved.ID, Revision: saved.Revision, Project: "demo", Environment: "dev", Variable: "STAGE_EXAMPLE"})
	t.Chdir(project)
	exe, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	t.Setenv("CLIPTOOLS_TEST_COMMAND_CHILD", "yes")
	t.Setenv("STAGE_EXAMPLE", "parent")
	t.Setenv("PARENT_EXAMPLE", "present")
	t.Setenv(envToken, sample())
	run := []string{"run", "--", exe, "-test.run=^TestMappedChild$"}
	export := []string{"env", "--output", ".env.local"}
	expect := func(want int, args []string) {
		t.Helper()
		got, err := projectCommand(args)
		if got != want || (err != nil) != (want == 1 || want == 2) {
			t.Fatalf("%s: unexpected exit code %d, want %d", args[0], got, want)
		}
	}
	for _, args := range [][]string{{"run"}, {"run", "wrong", "program"}, {"env", "--output"}, {"env", "--output", ".env", "extra"}} {
		expect(2, args)
	}
	expect(1, run)
	link := Request{Op: "map", Path: project, Project: "demo", Environment: "dev"}
	h.owner(link)
	t.Chdir(subdir)
	expect(1, run)
	t.Chdir(project)
	key, err := localRoot(project)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := call(envelope{Request: Request{Op: cliOp, Path: key, Revision: saved.Revision}}); err == nil {
		t.Fatal("old mapping revision accepted")
	}
	// Existing dotenv entries may trigger diagnostics, never substitutions or rewrites.
	contents := []byte("STAGE_EXAMPLE=local\n# saved\nUNRELATED=other\n")
	if err := os.WriteFile(".env", contents, 0600); err != nil {
		t.Fatal(err)
	}
	expect(17, run)
	if !bytes.Equal(readFile(t, ".env"), contents) {
		t.Fatal("run changed the existing dotenv")
	}
	if os.Getenv("STAGE_EXAMPLE") != "parent" || os.Getenv(envToken) == "" {
		t.Fatal("changed parent environment")
	}
	expect(1, []string{"run", "--", filepath.Join(project, "not-an-executable")})
	expect(1, []string{"env", "--output", "../.env"})
	init := exec.Command("git", "init", "-q")
	for _, entry := range os.Environ() {
		if !strings.HasPrefix(strings.ToUpper(entry), "GIT_") {
			init.Env = append(init.Env, entry)
		}
	}
	if err := init.Run(); err != nil {
		t.Fatal(err)
	}
	// Override user-wide ignore rules to make this fixture deterministic.
	if err := os.WriteFile(".gitignore", []byte("!.env.local\n"), 0600); err != nil {
		t.Fatal(err)
	}
	expect(1, export)
	if _, err := os.Stat(".env.local"); !os.IsNotExist(err) {
		t.Fatal("created a non-ignored file")
	}
	if err := os.WriteFile(".gitignore", []byte(".env.local\n"), 0600); err != nil {
		t.Fatal(err)
	}
	expect(0, export)
	original := readFile(t, ".env.local")
	if !bytes.Contains(original, []byte("fixture-value")) {
		t.Fatal("missing mapped value")
	}
	expect(1, export)
	if !bytes.Equal(original, readFile(t, ".env.local")) {
		t.Fatal("overwrote existing dotenv")
	}
	if err := os.Remove(".env.local"); err != nil {
		t.Fatal(err)
	}
	h.owner(Request{Op: "unmap", Path: project})
	expect(1, run)
	h.owner(link)
	h.owner(Request{Op: secretSet, ID: saved.ID, Revision: bound.Revision, Personal: new(true)})
	expect(1, run)
	expect(1, export)
	if _, err := os.Stat(".env.local"); !os.IsNotExist(err) {
		t.Fatal("exported a personal-only value")
	}
}

func TestFailedVaultWriteDoesNotAdvanceMemoryOrLeavePartialFiles(t *testing.T) {
	root := t.TempDir()
	s, err := newServer(filepath.Join(root, "device"))
	if err != nil {
		t.Fatal(err)
	}
	created, err := s.local(Request{Op: "create", Value: sample()})
	if err != nil {
		t.Fatal(err)
	}
	before := readFile(t, created.Path)
	// A directory cannot be atomically replaced by the backup file.
	if err := os.Mkdir(created.Path+".bak", 0700); err != nil {
		t.Fatal(err)
	}
	change := Request{Op: secretSet, Name: "fixture", Value: sample(), Revision: created.Revision}
	if _, err := s.local(change); !errors.Is(err, errWrite) {
		t.Fatal("expected backup failure", err)
	}
	if len(s.book.entries) != 0 || s.book.revision != created.Revision || !bytes.Equal(before, readFile(t, created.Path)) {
		t.Fatal("failed backup committed state")
	}
	files, err := os.ReadDir(root)
	if err != nil {
		t.Fatal(err)
	}
	for _, file := range files {
		if match, _ := filepath.Match(".cliptools-*", file.Name()); match {
			t.Fatal("temporary file left behind")
		}
	}
	if err := os.Remove(created.Path + ".bak"); err != nil {
		t.Fatal(err)
	}
	if _, err := s.local(change); err != nil {
		t.Fatal("retry failed", err)
	}
	if !bytes.Equal(before, readFile(t, created.Path+".bak")) {
		t.Fatal("incorrect backup")
	}
}
