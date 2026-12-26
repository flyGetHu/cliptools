// Package vault owns the portable database. Device grants, runtime mappings and
// activity are deliberately kept outside the file copied to other computers.
package vault

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/gofrs/flock"
	kp "github.com/tobischo/gokeepasslib/v3"
	w "github.com/tobischo/gokeepasslib/v3/wrappers"
)

const (
	vaultFormat = "cliptools/v1"
	schemaKey   = "Cliptools.Schema"
	bindingsKey = "Cliptools.Bindings"
	kindKey     = "Cliptools.Kind"
	privateKey  = "Cliptools.Personal"
	archiveKey  = "Cliptools.Archived"
	maxFile     = 16 << 20
	maxItems    = 4096
)

var (
	errConflict = errors.New("密钥库已变化，请刷新后再操作")
	errRead     = errors.New("主密码错误、文件损坏或不支持此格式，原文件未更改")
	errWrite    = errors.New("保存失败，请检查目录权限和剩余空间")
	errFormat   = errors.New("请选择由 cliptools 创建的 KDBX 4.1 库，外部库不会被改写")
	errInput    = errors.New("请检查必填内容、字段格式和长度")
	errLocked   = errors.New("请先在 cliptools 的「密钥」中解锁")
	errMissing  = errors.New("找不到可用条目")
	errDenied   = errors.New("此客户端未授权或授权已撤销")
)

type Binding struct {
	Project     string `json:"project"`
	Environment string `json:"environment"`
	Variable    string `json:"variable"`
	Field       string `json:"field"`
}

type Book struct {
	root           kp.UUID
	entries        []kp.Entry
	path, revision string
	credentials    *kp.DBCredentials
}

func uid(u kp.UUID) string   { return hex.EncodeToString(u[:]) }
func digest(b []byte) string { h := sha256.Sum256(b); return hex.EncodeToString(h[:]) }

func put(e *kp.Entry, key, value string, protected bool) {
	v := kp.ValueData{Key: key, Value: kp.V{Content: value, Protected: w.NewBoolWrapper(protected)}}
	if i := e.GetIndex(key); i >= 0 {
		e.Values[i] = v
	} else {
		e.Values = append(e.Values, v)
	}
}
func links(e *kp.Entry) []Binding {
	var rows []Binding
	if json.Unmarshal([]byte(e.GetContent(bindingsKey)), &rows) != nil {
		return nil
	}
	return rows
}
func setLinks(e *kp.Entry, rows []Binding) {
	if rows == nil {
		rows = []Binding{}
	}
	data, _ := json.Marshal(rows)
	put(e, bindingsKey, string(data), false)
}
func entryCopy(e kp.Entry) kp.Entry {
	e.Values = slices.Clone(e.Values)
	return e
}
func boundedFile(path string, limit int64) ([]byte, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil || !info.Mode().IsRegular() || info.Size() > limit {
		return nil, errRead
	}
	data, err := io.ReadAll(io.LimitReader(f, limit+1))
	if err != nil || int64(len(data)) > limit {
		return nil, errRead
	}
	return data, nil
}

// Reject oversized work factors and truncated lengths before invoking the
// decoder. This is an envelope limit, not a substitute for KDBX authentication.
func boundedHeader(raw []byte) bool {
	if len(raw) < 12 || !bytes.Equal(raw[:12], []byte{3, 217, 162, 154, 103, 251, 75, 181, 1, 0, 4, 0}) {
		return false
	}
	b := raw[12:]
	seen := map[byte]bool{}
	take := func(p *[]byte) ([]byte, bool) {
		if len(*p) < 4 {
			return nil, false
		}
		size := binary.LittleEndian.Uint32(*p)
		if size > 65536 || int(size) > len(*p)-4 {
			return nil, false
		}
		part := (*p)[4 : 4+size]
		*p = (*p)[4+size:]
		return part, true
	}
	for len(b) > 4 {
		id := b[0]
		b = b[1:]
		data, ok := take(&b)
		if !ok || seen[id] {
			return false
		}
		seen[id] = true
		if id == 0 {
			return seen[11] && seen[2] && seen[4] && seen[7] && len(b) >= 64
		}
		if id != 11 {
			continue
		}
		if len(data) < 3 {
			return false
		}
		data = data[2:]
		params := map[string][]byte{}
		for len(data) > 0 && data[0] != 0 {
			data = data[1:]
			key, ok := take(&data)
			if !ok {
				return false
			}
			val, ok := take(&data)
			if !ok || params[string(key)] != nil {
				return false
			}
			params[string(key)] = val
		}
		if len(data) != 1 || !bytes.Equal(params["$UUID"], kp.KdfArgon2id) || len(params["I"]) != 8 || len(params["M"]) != 8 || len(params["P"]) != 4 {
			return false
		}
		mem, it, p := binary.LittleEndian.Uint64(params["M"]), binary.LittleEndian.Uint64(params["I"]), binary.LittleEndian.Uint32(params["P"])
		if mem < 8<<20 || mem > 256<<20 || it < 1 || it > 12 || p < 1 || p > 16 {
			return false
		}
	}
	return false
}

func decode(data []byte, cred *kp.DBCredentials) (book *Book, err error) {
	defer func() {
		if recover() != nil {
			book = nil
			err = errRead
		}
	}()
	if !boundedHeader(data) {
		return nil, errFormat
	}
	db := kp.NewDatabase()
	db.Credentials = cred
	if kp.NewDecoder(bytes.NewReader(data)).Decode(db) != nil || db.UnlockProtectedEntries() != nil {
		return nil, errRead
	}
	groups := db.Content.Root.Groups
	if len(groups) != 1 || groups[0].UUID.IsZero() || groups[0].Name != vaultFormat || len(groups[0].Groups) > 0 || len(groups[0].Entries) > maxItems {
		return nil, errFormat
	}
	b := &Book{root: groups[0].UUID, entries: groups[0].Entries, credentials: cred, revision: digest(data)}
	ids := map[kp.UUID]bool{}
	for i := range b.entries {
		e := &b.entries[i]
		if e.UUID.IsZero() || ids[e.UUID] || e.GetContent(schemaKey) != vaultFormat || len(e.Histories) > 0 || len(e.Binaries) > 0 || len(e.CustomData) > 0 || e.Times.LastModificationTime == nil {
			return nil, errFormat
		}
		ids[e.UUID] = true
		if !json.Valid([]byte(e.GetContent(bindingsKey))) || links(e) == nil {
			return nil, errFormat
		}
		fields := map[string]bool{}
		for _, v := range e.Values {
			if fields[v.Key] || !supportedField(v.Key) {
				return nil, errFormat
			}
			fields[v.Key] = true
		}
	}
	if b.validate() != nil {
		return nil, errFormat
	}
	return b, nil
}

func (b *Book) encode() ([]byte, error) {
	// A fresh database gives every revision fresh encryption material. Keep
	// stable group/entry UUIDs so bindings survive renames and machine changes.
	db := kp.NewDatabase(kp.WithDatabaseKDBXVersion41())
	db.Credentials = b.credentials
	k := db.Header.FileHeaders.KdfParameters
	k.UUID = kp.KdfArgon2id
	k.Memory = 64 << 20
	k.Iterations = 3
	group := kp.NewGroup()
	group.UUID = b.root
	group.Name = vaultFormat
	for _, e := range b.entries {
		group.Entries = append(group.Entries, entryCopy(e))
	}
	db.Content.Meta.DatabaseName = "cliptools"
	db.Content.Root.Groups = []kp.Group{group}
	var out bytes.Buffer
	if db.LockProtectedEntries() != nil || kp.NewEncoder(&out).Encode(db) != nil || out.Len() > maxFile {
		return nil, errWrite
	}
	check, err := decode(out.Bytes(), b.credentials)
	if err != nil || check.root != b.root || len(check.entries) != len(b.entries) {
		return nil, errWrite
	}
	for i, e := range check.entries {
		if e.UUID != b.entries[i].UUID || !slices.Equal(e.Values, b.entries[i].Values) {
			return nil, errWrite
		}
	}
	return out.Bytes(), nil
}

func writeFile(path string, data []byte, create bool) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".cliptools-*")
	if err != nil {
		return errWrite
	}
	defer os.Remove(f.Name())
	if _, err = f.Write(data); err == nil {
		err = f.Sync()
	}
	if closeErr := f.Close(); err != nil || closeErr != nil {
		return errWrite
	}
	if create {
		err = os.Link(f.Name(), path)
	} else {
		err = os.Rename(f.Name(), path)
	}
	if err != nil {
		return errWrite
	}
	return nil
}
func (b *Book) current() ([]byte, error) {
	fi, err := os.Lstat(b.path)
	if err != nil || !fi.Mode().IsRegular() {
		return nil, errConflict
	}
	data, err := boundedFile(b.path, maxFile)
	if err != nil || digest(data) != b.revision {
		return nil, errConflict
	}
	return data, nil
}
func (b *Book) save() error {
	if err := b.validate(); err != nil {
		return err
	}
	data, err := b.encode()
	if err != nil {
		return err
	}
	lock := flock.New(b.path + ".lock")
	if ok, err := lock.TryLock(); err != nil || !ok {
		return errConflict
	}
	defer lock.Close()
	creating := b.revision == ""
	if !creating {
		prev, err := b.current()
		if err != nil {
			return err
		}
		if err = writeFile(b.path+".bak", prev, false); err != nil {
			return err
		}
		if _, err = b.current(); err != nil {
			return err
		}
	} else if _, err := os.Lstat(b.path); !os.IsNotExist(err) {
		return errors.New("同名文件已存在，请打开或另选位置")
	}
	if err = writeFile(b.path, data, creating); err != nil {
		return err
	}
	b.revision = digest(data)
	return nil
}
func load(path, pass string, create bool) (*Book, error) {
	if !filepath.IsAbs(path) || !strings.EqualFold(filepath.Ext(path), ".kdbx") || pass == "" || !utf8.ValidString(pass) || len(pass) > 4096 {
		return nil, errInput
	}
	cred := kp.NewPasswordCredentials(pass)
	if create {
		if utf8.RuneCountInString(pass) < 10 {
			return nil, errors.New("请使用至少 10 个字符的主密码")
		}
		b := &Book{path: path, root: kp.NewUUID(), credentials: cred}
		if err := b.save(); err != nil {
			return nil, err
		}
		return b, nil
	}
	info, err := os.Lstat(path)
	if err != nil || !info.Mode().IsRegular() {
		return nil, errRead
	}
	raw, err := boundedFile(path, maxFile)
	if err != nil {
		return nil, errRead
	}
	b, err := decode(raw, cred)
	if err != nil {
		return nil, err
	}
	b.path = path
	return b, nil
}
func touched(e *kp.Entry) {
	stamp := w.Now()
	stamp.Time = time.Now().UTC().Truncate(time.Second)
	e.Times.LastModificationTime = &stamp
}
