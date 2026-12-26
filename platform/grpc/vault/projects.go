package vault

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"maps"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"slices"
	"strings"
	"unicode/utf8"

	"github.com/joho/godotenv"
)

func localRoot(path string) (string, error) {
	root, err := filepath.EvalSymlinks(path)
	if runtime.GOOS == "windows" {
		root = strings.ToLower(root)
	}
	return root, err
}

// Local project roots are paired in the desktop. A checkout cannot grant
// itself secrets by declaring a project name in a file it controls.
func (s *server) environment(path, revision string) (Reply, error) {
	p, ok := s.cfg.Roots[path]
	if !ok {
		return Reply{}, errors.New("请先在「密钥 → 项目目录」关联当前工作目录")
	}
	b := s.book
	if revision != "" && revision != b.revision {
		return Reply{}, errConflict
	}
	vars := map[string]string{}
	used := map[string]bool{}
	for i := range b.entries {
		e := &b.entries[i]
		if archived(e) || personal(e) {
			continue
		}
		for _, l := range links(e) {
			if p.Project == l.Project && p.Environment == l.Environment {
				vars[l.Variable] = e.GetContent(l.Field)
				used[uid(e.UUID)] = true
			}
		}
	}
	if len(vars) == 0 {
		return Reply{}, errors.New("此项目环境没有可用的密钥绑定")
	}
	s.recordBatch(used, "项目取值")
	return Reply{Revision: b.revision, Variables: vars}, nil
}

func mergedEnv(existing []string, vars map[string]string) []string {
	var result []string
	for _, v := range existing {
		key, _, _ := strings.Cut(v, "=")
		if strings.EqualFold(key, envToken) {
			continue
		}
		_, bound := vars[key]
		if runtime.GOOS == "windows" {
			for name := range vars {
				if strings.EqualFold(name, key) {
					bound = true
				}
			}
		}
		if !bound {
			result = append(result, v)
		}
	}
	for _, key := range slices.Sorted(maps.Keys(vars)) {
		result = append(result, key+"="+vars[key])
	}
	return result
}
func gitCheck(root, file string) bool {
	// Only inspect local ignore/tracking state. Do not execute project hooks.
	git := func(args ...string) error {
		cmd := exec.Command("git", append([]string{"-C", root, "-c", "core.fsmonitor=false"}, args...)...)
		var env []string
		for _, v := range os.Environ() {
			if !strings.HasPrefix(strings.ToUpper(v), "GIT_") {
				env = append(env, v)
			}
		}
		cmd.Env = env
		return cmd.Run()
	}
	return git("check-ignore", "-q", "--", file) == nil
}
func materialize(root, name string, values map[string]string) error {
	if name != ".env" && name != ".env.local" && name != ".env.cliptools" {
		return errors.New("请选择 .env、.env.local 或 .env.cliptools")
	}
	path := filepath.Join(root, name)
	if _, err := os.Lstat(path); !os.IsNotExist(err) {
		return errors.New("目标文件已存在，未覆盖")
	}
	if !gitCheck(root, name) {
		return errors.New("请先确保输出文件被 Git 忽略且未跟踪")
	}
	data, err := godotenv.Marshal(values)
	if err != nil {
		return errInput
	}
	back, err := godotenv.Unmarshal(data)
	if err != nil || !maps.Equal(values, back) {
		return errors.New("该值无法无损表示为 dotenv，请改用 run")
	}
	return writeFile(path, []byte(data+"\n"), true)
}

func projectCommand(args []string) (int, error) {
	if len(args) < 3 || args[0] == "run" && args[1] != "--" || args[0] == "env" && (len(args) != 3 || args[1] != "--output") {
		return 2, errors.New("用法：cliptools run -- 程序 参数… 或 cliptools env --output .env.local")
	}
	root, err := os.Getwd()
	if err != nil {
		return 1, errInput
	}
	root, err = localRoot(root)
	if err != nil {
		return 1, errInput
	}
	out, err := call(envelope{Request: Request{Op: cliOp, Path: root}})
	if err != nil {
		return 1, err
	}
	if args[0] == "env" {
		if err = materialize(root, args[2], out.Variables); err != nil {
			return 1, err
		}
		fmt.Fprintln(os.Stderr, "已生成本机明文配置，仅供兼容旧项目使用，换值后请重新生成")
		return 0, nil
	}
	for _, filename := range []string{".env", ".env.local"} {
		path := filepath.Join(root, filename)
		fi, err := os.Lstat(path)
		if os.IsNotExist(err) {
			continue
		}
		// Diagnostics must not prevent projects using symlinks or large
		// dotenv files from receiving their mapped process environment.
		if err != nil || !fi.Mode().IsRegular() {
			fmt.Fprintf(os.Stderr, "未检查 %s 的重名变量，请核对项目读取顺序。\n", filename)
			continue
		}
		content, err := boundedFile(path, 1<<20)
		if err != nil {
			fmt.Fprintf(os.Stderr, "无法检查 %s 的重名变量，请核对项目读取顺序。\n", filename)
			continue
		}
		for _, line := range bytes.Split(content, []byte("\n")) {
			m := assignment.FindSubmatch(line)
			if m == nil {
				continue
			}
			if _, ok := out.Variables[string(m[1])]; ok {
				fmt.Fprintf(os.Stderr, "注意 %s 中已有 %s，进程使用密钥库值。检查框架是否优先读取文件。\n", filename, m[1])
			}
		}
	}
	cmd := exec.Command(args[2], args[3:]...)
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	cmd.Env = mergedEnv(os.Environ(), out.Variables)
	if err := cmd.Run(); err != nil {
		var status *exec.ExitError
		if errors.As(err, &status) {
			return status.ExitCode(), nil
		}
		return 1, errors.New("未能启动目标程序，请检查可执行文件和工作目录")
	}
	return 0, nil
}

// The importer is explicitly file-selected and never invokes a shell or expands
// substitutions. Only the chosen entry is reread and committed.
type preview struct{ path, revision string }

var assignment = regexp.MustCompile(`^\s*(?:export\s+)?([A-Za-z_][A-Za-z_0-9]*)\s*=\s*(.*)$`)
var safeBare = regexp.MustCompile(`^[a-zA-Z0-9+._:@,%/=-]+$`)

func parseEnv(data []byte) (map[string]string, int) {
	rows := map[string]string{}
	seen := map[string]bool{}
	skipped := 0
	for _, line := range strings.Split(string(data), "\n") {
		line = strings.TrimSpace(line)
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		m := assignment.FindStringSubmatch(line)
		if m == nil || !allowedVariable(m[1]) {
			skipped++
			continue
		}
		key, v := m[1], m[2]
		if seen[key] {
			delete(rows, key)
			skipped++
			continue
		}
		seen[key] = true
		switch {
		case safeBare.MatchString(v):
		case len(v) > 2 && v[0] == '\'' && v[len(v)-1] == '\'' && !strings.Contains(v[1:len(v)-1], "'"):
			v = v[1 : len(v)-1]
		case len(v) > 2 && v[0] == '"' && v[len(v)-1] == '"' && !strings.ContainsAny(v[1:len(v)-1], "\"\\$\x60"):
			v = v[1 : len(v)-1]
		default:
			skipped++
			continue
		}
		if !utf8.ValidString(v) || strings.ContainsRune(v, 0) || len(v) > 65536 {
			skipped++
			continue
		}
		rows[key] = v
	}
	return rows, skipped
}

func (s *server) importAction(r Request) (Reply, error) {
	if r.Op == "preview" {
		s.importFile = nil
	}
	if r.Op == "import" {
		if s.importFile == nil {
			return Reply{}, errConflict
		}
		r.Path = s.importFile.path
	}
	name := filepath.Base(r.Path)
	if !filepath.IsAbs(r.Path) || (name != ".env" && !strings.HasPrefix(name, ".env.") && name != "secrets.zsh") {
		return Reply{}, errors.New("请选择 .env、.env.* 或 secrets.zsh")
	}
	fi, err := os.Lstat(r.Path)
	if err != nil || !fi.Mode().IsRegular() {
		return Reply{}, errInput
	}
	data, err := boundedFile(r.Path, 1<<20)
	if err != nil {
		return Reply{}, errors.New("无法读取选定的配置文件")
	}
	values, skipped := parseEnv(data)
	out := Reply{Revision: s.book.revision}
	if r.Op == "preview" {
		s.importFile = &preview{r.Path, digest(data)}
		out.Message = fmt.Sprintf("可选 %d 项，跳过 %d 行。仅导入所选变量，原文件保留。", len(values), skipped)
		for _, key := range slices.Sorted(maps.Keys(values)) {
			item := Item{Name: key}
			for i := range s.book.entries {
				e := &s.book.entries[i]
				if !archived(e) && e.GetPassword() == values[key] {
					item.Places = "值相同 · " + e.GetTitle()
					break
				}
			}
			out.Items = append(out.Items, item)
		}
		return out, nil
	}
	if s.importFile.revision != digest(data) || values[r.Variable] == "" {
		return Reply{}, errConflict
	}
	// A duplicate match is a hint only; sharing an entry is explicit.
	r.Op = secretSet
	r.Value = values[r.Variable]
	r.ID = ""
	r.Field = passwordField
	if r.Name == "" {
		r.Name = r.Variable
	}
	return s.book.act(r, true)
}
func readStrict(data []byte, v any) bool {
	d := json.NewDecoder(bytes.NewReader(data))
	d.DisallowUnknownFields()
	return json.Valid(data) && d.Decode(v) == nil
}
