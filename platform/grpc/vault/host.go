package vault

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"crypto/subtle"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"sync"
	"time"
)

const (
	maxMessage = 2 << 20
	envToken   = "CLIPTOOLS_VAULT_TOKEN"
	cliOp      = "project_environment"
)

type profile struct{ Project, Environment string }
type config struct {
	Path, Book, Grant string
	Remember          bool
	Roots             map[string]profile
}
type server struct {
	mu         sync.Mutex
	home       string
	cfg        config
	book       *Book
	recent     map[string]string
	importFile *preview
}

func homeDir() (string, error) {
	dir := os.Getenv("CLIPTOOLS_DATA_DIR")
	if dir == "" {
		if runtime.GOOS == "windows" {
			dir = filepath.Join(os.Getenv("APPDATA"), "com.flygethu.cliptools")
		} else {
			home, err := os.UserHomeDir()
			if err != nil {
				return "", err
			}
			dir = filepath.Join(home, "Library", "Application Support", "com.flygethu.cliptools", "native")
		}
	}
	if !filepath.IsAbs(dir) {
		return "", errors.New("密钥服务需要绝对数据目录")
	}
	return filepath.Join(dir, "vault-device"), nil
}

func newServer(home string) (*server, error) {
	if err := os.MkdirAll(home, 0700); err != nil {
		return nil, errWrite
	}
	cfg := config{Path: filepath.Join(filepath.Dir(home), "secrets.kdbx")}
	data, err := boundedFile(filepath.Join(home, "settings.json"), 256<<10)
	if err == nil {
		if json.Unmarshal(data, &cfg) != nil || !filepath.IsAbs(cfg.Path) {
			return nil, errors.New("设备设置无法读取，已停止自动打开")
		}
	} else if !os.IsNotExist(err) {
		return nil, errRead
	}
	return &server{home: home, cfg: cfg}, nil
}
func (s *server) persist(c config) error {
	data := marshal(c)
	if len(data) > 256<<10 {
		return errWrite
	}
	if err := writeFile(filepath.Join(s.home, "settings.json"), data, false); err != nil {
		return err
	}
	s.cfg = c
	return nil
}
func activity(op string) string {
	switch op {
	case secretGet:
		return "取值"
	case secretSet:
		return "保存"
	case secretBind:
		return "添加引用"
	case secretUnbind:
		return "解除引用"
	case secretArchive:
		return "归档"
	case "restore":
		return "恢复"
	}
	return "维护"
}
func (s *server) record(id, action string) {
	s.recordBatch(map[string]bool{id: true}, action)
}
func (s *server) recordBatch(ids map[string]bool, action string) {
	timestamp := time.Now().Format("2006-01-02 15:04")
	for id := range ids {
		s.recent[id] = timestamp + "  " + action
	}
	if writeFile(filepath.Join(s.home, s.cfg.Book+".usage"), marshal(s.recent), false) != nil {
		for id := range ids {
			s.recent[id] = "未能保存使用记录"
		}
	}
}
func (s *server) open(r Request) error {
	if r.Path == "" {
		r.Path = s.cfg.Path
	}
	b, err := load(filepath.Clean(r.Path), r.Value, r.Op == "create")
	if err != nil {
		return err
	}
	c := s.cfg
	if c.Book != uid(b.root) {
		c = config{Book: uid(b.root)}
	}
	c.Path = b.path
	if err = s.persist(c); err != nil {
		return err
	}
	s.book = b
	s.importFile = nil
	s.recent = map[string]string{}
	if data, err := boundedFile(filepath.Join(s.home, c.Book+".usage"), 1<<20); err == nil {
		var items map[string]string
		if json.Unmarshal(data, &items) == nil && items != nil {
			s.recent = items
		}
	}
	return nil
}
func (s *server) local(r Request) (Reply, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := Reply{}
	switch r.Op {
	case "lock":
		s.book = nil
		s.importFile = nil
		s.recent = nil
	case "create", "unlock":
		if err := s.open(r); err != nil {
			return out, err
		}
	case "status":
		// If another device replaced this file, return a locked status.
		if s.book != nil {
			_ = s.ready()
		}
	case "remember", "forget":
		if s.cfg.Book == "" || (r.Op == "remember" && s.book == nil) {
			return out, errLocked
		}
		c := s.cfg
		c.Remember = r.Op == "remember"
		if err := s.persist(c); err != nil {
			return out, err
		}
	case "authorize", "revoke":
		if r.Op == "authorize" {
			if err := s.ready(); err != nil {
				return out, err
			}
		}
		c := s.cfg
		if r.Op == "authorize" {
			token := make([]byte, 32)
			rand.Read(token)
			out.Value = base64.RawURLEncoding.EncodeToString(token)
			c.Grant = digest([]byte(out.Value))
		} else {
			c.Grant = ""
		}
		if err := s.persist(c); err != nil {
			return Reply{}, err
		}
	case "map", "unmap":
		if s.book == nil {
			return out, errLocked
		}
		if !filepath.IsAbs(r.Path) || r.Op == "map" && (!label(r.Project) || !label(r.Environment)) {
			return out, errInput
		}
		p, err := localRoot(r.Path)
		if err != nil {
			return out, errInput
		}
		info, err := os.Stat(p)
		if err != nil || !info.IsDir() {
			return out, errInput
		}
		c := s.cfg
		c.Roots = map[string]profile{}
		for k, v := range s.cfg.Roots {
			c.Roots[k] = v
		}
		pr := profile{r.Project, r.Environment}
		if old, ok := c.Roots[p]; r.Op == "map" && ok && old != pr {
			return out, errors.New("该目录已关联其他项目，请先解除关联")
		}
		if r.Op == "map" {
			c.Roots[p] = pr
		} else {
			if _, ok := c.Roots[p]; !ok {
				return out, errors.New("所选目录尚未关联")
			}
			delete(c.Roots, p)
		}
		if err = s.persist(c); err != nil {
			return out, err
		}
	default:
		if err := s.ready(); err != nil {
			return out, err
		}
		var err error
		if r.Op == "preview" || r.Op == "import" {
			out, err = s.importAction(r)
		} else {
			out, err = s.book.act(r, true)
		}
		if err != nil {
			return Reply{}, err
		}
		if out.ID != "" {
			s.record(out.ID, "本机 · "+activity(r.Op))
			if r.Op != secretGet {
				out.Items = []Item{details(s.book.entry(out.ID, true), true)}
			}
		}
		for i := range out.Items {
			out.Items[i].Last = s.recent[out.Items[i].ID]
		}
	}
	if s.cfg.Book != "" {
		out.Account = digest([]byte(s.home + "|" + s.cfg.Book))
	}
	out.Remember = s.cfg.Remember
	out.Path = s.cfg.Path
	out.Unlocked = s.book != nil
	out.Authorized = s.cfg.Grant != ""
	if s.book != nil {
		out.Revision = s.book.revision
		for path, p := range s.cfg.Roots {
			out.Mappings = append(out.Mappings, p.Project+"/"+p.Environment+" · "+path)
		}
		slices.Sort(out.Mappings)
	}
	return out, nil
}
func (s *server) ready() error {
	if s.book == nil {
		return errLocked
	}
	_, err := s.book.current()
	if err != nil {
		s.book = nil
		s.importFile = nil
		return errors.New("文件已被替换或移动，请重新解锁")
	}
	return nil
}

type envelope struct {
	Token   string  `json:"token,omitempty"`
	Request Request `json:"request"`
}

// The desktop's inherited pipe is the only management channel. The local
// socket can neither unlock the vault nor grant itself access.
func (s *server) remote(q envelope) (Reply, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	r := q.Request
	if r.Op == cliOp {
		if err := s.ready(); err != nil {
			return Reply{}, err
		}
		return s.environment(r.Path, r.Revision)
	}
	if s.cfg.Grant == "" || subtle.ConstantTimeCompare([]byte(s.cfg.Grant), []byte(digest([]byte(q.Token)))) != 1 || !agentTool(r.Op) {
		return Reply{}, errDenied
	}
	if err := s.ready(); err != nil {
		return Reply{}, err
	}
	out, err := s.book.act(r, false)
	if err == nil && out.ID != "" {
		s.record(out.ID, "MCP · "+activity(r.Op))
	}
	for i := range out.Items {
		out.Items[i].Last = s.recent[out.Items[i].ID]
	}
	return out, err
}
func toReply(out Reply, err error) []byte {
	if err != nil {
		return marshal(Reply{Error: err.Error()})
	}
	data := marshal(out)
	if len(data) > maxMessage {
		return marshal(Reply{Error: "结果过长，请缩小范围"})
	}
	return data
}
func serveConnection(conn net.Conn, s *server) {
	defer conn.Close()
	if conn.SetDeadline(time.Now().Add(12*time.Second)) != nil {
		return
	}
	// call writes one newline-delimited envelope. Never dispatch a valid
	// prefix of a longer, malformed message or wait for a second line.
	line, err := bufio.NewReader(io.LimitReader(conn, maxMessage+1)).ReadBytes('\n')
	var q envelope
	if err != nil || len(line) > maxMessage || !readStrict(line, &q) {
		return
	}
	if _, err := conn.Write(toReply(s.remote(q))); err != nil {
		return
	}
}
func control(in io.Reader, out io.Writer, s *server) error {
	scan := bufio.NewScanner(in)
	scan.Buffer(make([]byte, 4096), maxMessage)
	for scan.Scan() {
		var r Request
		result := toReply(Reply{}, errInput)
		if json.Unmarshal(scan.Bytes(), &r) == nil {
			result = toReply(s.local(r))
		}
		if err := binary.Write(out, binary.LittleEndian, uint32(len(result))); err != nil {
			return err
		}
		if _, err := out.Write(result); err != nil {
			return err
		}
	}
	return scan.Err()
}
func Host(in io.Reader, out io.Writer) error {
	home, err := homeDir()
	if err != nil {
		return err
	}
	s, err := newServer(home)
	if err != nil {
		return err
	}
	listener, cleanup, err := listenLocal()
	if err != nil {
		return err
	}
	ctx, cancel := context.WithCancel(context.Background())
	var workers sync.WaitGroup
	defer func() {
		cancel()
		cleanup()
		workers.Wait()
	}()
	endpoint := filepath.Join(home, "endpoint")
	if err = writeFile(endpoint, []byte(listener.Addr().String()), false); err != nil {
		return err
	}
	defer func() {
		data, err := os.ReadFile(endpoint)
		if err == nil && string(data) == listener.Addr().String() {
			os.Remove(endpoint)
		}
	}()
	workers.Go(func() {
		for {
			conn, err := listener.Accept()
			if err != nil {
				return
			}
			workers.Go(func() {
				stop := context.AfterFunc(ctx, func() { conn.Close() })
				defer stop()
				serveConnection(conn, s)
			})
		}
	})
	err = control(in, out, s)
	// Revoke in-memory access before waiting on previously accepted clients.
	_, _ = s.local(Request{Op: "lock"})
	return err
}
func call(q envelope) (Reply, error) {
	fail := errors.New("请在同一用户的 cliptools 中打开并解锁密钥库")
	home, err := homeDir()
	if err != nil {
		return Reply{}, fail
	}
	address, err := boundedFile(filepath.Join(home, "endpoint"), 4096)
	if err != nil || bytes.IndexByte(address, 0) >= 0 {
		return Reply{}, fail
	}
	conn, err := dialLocal(strings.TrimSpace(string(address)))
	if err != nil {
		return Reply{}, fail
	}
	defer conn.Close()
	if conn.SetDeadline(time.Now().Add(15*time.Second)) != nil {
		return Reply{}, fail
	}
	if err = json.NewEncoder(conn).Encode(q); err != nil {
		return Reply{}, fail
	}
	var reply Reply
	if json.NewDecoder(io.LimitReader(conn, maxMessage)).Decode(&reply) != nil {
		return Reply{}, errors.New("操作结果未知，请刷新核对后再试")
	}
	if reply.Error != "" {
		return Reply{}, errors.New(reply.Error)
	}
	return reply, nil
}
