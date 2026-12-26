package vault

import (
	"encoding/json"
	"errors"
	"regexp"
	"slices"
	"strings"
	"unicode"
	"unicode/utf8"

	kp "github.com/tobischo/gokeepasslib/v3"
)

const (
	secretList     = "secret_list"
	secretSearch   = "secret_search"
	secretUsage    = "secret_usage"
	projectSecrets = "project_secrets"
	secretGet      = "secret_get"
	secretSet      = "secret_set"
	secretBind     = "secret_bind"
	secretUnbind   = "secret_unbind"
	secretArchive  = "secret_archive"
	passwordField  = "Password"
	userField      = "UserName"
)

type Request struct {
	Op          string  `json:"op"`
	ID          string  `json:"id,omitempty"`
	Revision    string  `json:"revision,omitempty"`
	Name        string  `json:"name,omitempty"`
	Kind        string  `json:"kind,omitempty"`
	User        *string `json:"username,omitempty"`
	Notes       *string `json:"notes,omitempty"`
	Personal    *bool   `json:"personal,omitempty"`
	Value       string  `json:"value,omitempty"`
	Field       string  `json:"field,omitempty"`
	Query       string  `json:"query,omitempty"`
	Project     string  `json:"project,omitempty"`
	Environment string  `json:"environment,omitempty"`
	Variable    string  `json:"variable,omitempty"`
	Path        string  `json:"path,omitempty"`
	Page        int     `json:"page,omitempty"`
}
type Item struct {
	ID       string    `json:"id"`
	Name     string    `json:"name"`
	Kind     string    `json:"kind"`
	User     string    `json:"username,omitempty"`
	Notes    string    `json:"notes,omitempty"`
	Personal bool      `json:"personal,omitempty"`
	Archived bool      `json:"archived,omitempty"`
	Bindings []Binding `json:"bindings"`
	Places   string    `json:"places"`
	Fields   []string  `json:"fields"`
	Updated  string    `json:"updated"`
	Last     string    `json:"last,omitempty"`
}
type Reply struct {
	Account    string            `json:"account,omitempty"`
	Remember   bool              `json:"remember,omitempty"`
	Error      string            `json:"error,omitempty"`
	Message    string            `json:"message,omitempty"`
	Revision   string            `json:"revision,omitempty"`
	Path       string            `json:"path,omitempty"`
	ID         string            `json:"id,omitempty"`
	Value      string            `json:"value,omitempty"`
	Items      []Item            `json:"items,omitempty"`
	Total      int               `json:"total"`
	Authorized bool              `json:"authorized,omitempty"`
	Unlocked   bool              `json:"unlocked,omitempty"`
	Mappings   []string          `json:"mappings,omitempty"`
	Variables  map[string]string `json:"variables,omitempty"`
}

var varName = regexp.MustCompile(`^[a-zA-Z_][a-zA-Z_0-9]{0,126}$`)

func clean(s string) bool {
	return s != "" && len(s) <= 180 && strings.TrimSpace(s) == s && strings.IndexFunc(s, unicode.IsControl) < 0
}
func label(s string) bool { return clean(s) && !strings.ContainsAny(s, "/\\=") }
func customField(s string) bool {
	return strings.HasPrefix(s, "Field.") && varName.MatchString(strings.TrimPrefix(s, "Field."))
}
func readable(s string) bool { return s == passwordField || s == userField || customField(s) }
func supportedField(s string) bool {
	switch s {
	case "Title", "Notes", "URL", schemaKey, kindKey, bindingsKey, privateKey, archiveKey:
		return true
	}
	return readable(s)
}
func personal(e *kp.Entry) bool { return e.GetContent(privateKey) == "yes" }
func archived(e *kp.Entry) bool { return e.GetContent(archiveKey) == "yes" }
func allowedVariable(name string) bool {
	n := strings.ToUpper(name)
	if !varName.MatchString(name) {
		return false
	}
	for _, prefix := range []string{"CLIPTOOLS_", "LD_", "DYLD_", "GIT_", "BASH_", "PYTHON", "NPM_CONFIG_", "COMPLUS_", "DOTNET_"} {
		if strings.HasPrefix(n, prefix) {
			return false
		}
	}
	switch n {
	case "PATH", "PATHEXT", "HOME", "USERPROFILE", "SHELL", "ENV", "ZDOTDIR", "NODE_OPTIONS", "JAVA_TOOL_OPTIONS", "JDK_JAVA_OPTIONS", "_JAVA_OPTIONS", "RUBYOPT", "PERL5OPT", "GODEBUG", "COMSPEC", "SYSTEMROOT", "WINDIR":
		return false
	}
	return true
}
func (b *Book) validate() error {
	if len(b.entries) > maxItems {
		return errInput
	}
	type address struct{ project, env, key string }
	seen := map[address]bool{}
	for i := range b.entries {
		e := &b.entries[i]
		if !clean(e.GetTitle()) || !clean(e.GetContent(kindKey)) || e.GetPassword() == "" || len(e.Values) > 48 || len(e.GetContent("Notes")) > 1024 || len(e.GetContent(userField)) > 256 {
			return errInput
		}
		for _, v := range e.Values {
			s := v.Value.Content
			if len(s) > 65536 || !utf8.ValidString(s) || strings.ContainsRune(s, 0) {
				return errInput
			}
			if (customField(v.Key) || v.Key == passwordField) && !v.Value.Protected.Bool {
				return errFormat
			}
			if v.Key == archiveKey || v.Key == privateKey {
				if s != "yes" && s != "no" {
					return errFormat
				}
			}
		}
		bindings := links(e)
		if len(bindings) > 64 {
			return errInput
		}
		for _, l := range bindings {
			if !label(l.Project) || !label(l.Environment) || !allowedVariable(l.Variable) || !readable(l.Field) || e.GetContent(l.Field) == "" {
				return errInput
			}
			if archived(e) {
				continue
			}
			key := address{l.Project, l.Environment, strings.ToUpper(l.Variable)}
			if seen[key] {
				return errors.New("同一项目和环境已绑定该变量，请先解除旧引用")
			}
			seen[key] = true
		}
	}
	return nil
}
func details(e *kp.Entry, local bool) Item {
	item := Item{ID: uid(e.UUID), Name: e.GetTitle(), Kind: e.GetContent(kindKey), Personal: personal(e), Archived: archived(e), Bindings: links(e), Updated: e.Times.LastModificationTime.Time.Local().Format("2006-01-02 15:04")}
	if local {
		item.User = e.GetContent(userField)
		item.Notes = e.GetContent("Notes")
	}
	for _, v := range e.Values {
		if readable(v.Key) && v.Value.Content != "" {
			item.Fields = append(item.Fields, v.Key)
		}
	}
	var rows []string
	for _, row := range item.Bindings {
		rows = append(rows, row.Project+"/"+row.Environment+" · "+row.Variable)
	}
	item.Places = strings.Join(rows, "，")
	return item
}
func matches(item Item, r Request) bool {
	if r.ID != "" && item.ID != r.ID {
		return false
	}
	if r.Project != "" && !slices.ContainsFunc(item.Bindings, func(l Binding) bool {
		return l.Project == r.Project && (r.Environment == "" || r.Environment == l.Environment)
	}) {
		return false
	}
	return strings.Contains(strings.ToLower(strings.Join([]string{item.Name, item.Kind, item.User, item.Notes, item.Places}, " ")), strings.ToLower(r.Query))
}
func agentTool(op string) bool {
	switch op {
	case secretList, secretSearch, secretUsage, projectSecrets, secretGet, secretSet, secretBind, secretUnbind, secretArchive:
		return true
	}
	return false
}
func (b *Book) entry(id string, local bool) *kp.Entry {
	for i := range b.entries {
		e := &b.entries[i]
		if uid(e.UUID) == id && (local || (!personal(e) && !archived(e))) {
			return e
		}
	}
	return nil
}

func (b *Book) act(r Request, local bool) (Reply, error) {
	out := Reply{Revision: b.revision}
	if !local && (!agentTool(r.Op) || r.Personal != nil || r.Path != "") {
		return out, errDenied
	}
	if r.Page < 0 || r.Page > maxItems || len(r.Query) > 512 {
		return out, errInput
	}
	if r.Field == "" {
		r.Field = passwordField
	}
	switch r.Op {
	case secretList, secretUsage, secretSearch, projectSecrets:
		if r.Op == projectSecrets && r.Project == "" || r.Op == secretUsage && r.ID == "" {
			return out, errInput
		}
		const pageSize = 32
		for i := range b.entries {
			e := &b.entries[i]
			if !local && (personal(e) || archived(e)) {
				continue
			}
			item := details(e, local)
			if !matches(item, r) {
				continue
			}
			if out.Total/pageSize == r.Page {
				out.Items = append(out.Items, item)
			}
			out.Total++
		}
		return out, nil
	case secretGet:
		e := b.entry(r.ID, local)
		if e == nil || archived(e) || !readable(r.Field) {
			return out, errMissing
		}
		if r.Revision != "" && r.Revision != b.revision {
			return out, errConflict
		}
		out.Value = e.GetContent(r.Field)
		if out.Value == "" {
			return out, errMissing
		}
		out.ID = r.ID
		return out, nil
	}
	if r.Revision == "" || r.Revision != b.revision {
		return out, errConflict
	}
	next := *b
	next.entries = slices.Clone(b.entries)
	var entry *kp.Entry
	if r.ID == "" && r.Op == secretSet {
		if !clean(r.Name) || r.Value == "" || r.Field != passwordField {
			return out, errInput
		}
		newEntry := kp.NewEntry()
		put(&newEntry, schemaKey, vaultFormat, false)
		put(&newEntry, kindKey, "API Key", false)
		setLinks(&newEntry, nil)
		next.entries = append(next.entries, newEntry)
		entry = &next.entries[len(next.entries)-1]
	} else {
		entry = next.entry(r.ID, local)
		if entry == nil {
			return out, errMissing
		}
		*entry = entryCopy(*entry)
	}
	switch r.Op {
	case secretSet:
		if r.Name == "" && r.Kind == "" && r.User == nil && r.Notes == nil && r.Personal == nil && r.Value == "" {
			return out, errInput
		}
		if r.Name != "" {
			put(entry, "Title", r.Name, false)
		}
		if r.Kind != "" {
			put(entry, kindKey, r.Kind, false)
		}
		if r.User != nil {
			put(entry, userField, *r.User, false)
		}
		if r.Notes != nil {
			put(entry, "Notes", *r.Notes, false)
		}
		if r.Personal != nil {
			put(entry, privateKey, flag(*r.Personal), false)
		}
		if r.Value != "" {
			if r.Field != passwordField && !customField(r.Field) {
				return out, errInput
			}
			put(entry, r.Field, r.Value, true)
		}
	case secretArchive, "restore":
		if r.Op == secretArchive && len(links(entry)) > 0 {
			return out, errors.New("仍有项目引用，请先解绑")
		}
		put(entry, archiveKey, flag(r.Op == secretArchive), false)
	case secretBind, secretUnbind:
		binding := Binding{r.Project, r.Environment, r.Variable, r.Field}
		rows := links(entry)
		if r.Op == secretBind {
			if archived(entry) {
				return out, errMissing
			}
			if slices.Contains(rows, binding) {
				out.ID = r.ID
				return out, nil
			}
			rows = append(rows, binding)
		} else {
			i := slices.Index(rows, binding)
			if i < 0 {
				return out, errMissing
			}
			rows = slices.Delete(rows, i, i+1)
		}
		setLinks(entry, rows)
	default:
		return out, errInput
	}
	touched(entry)
	if err := next.save(); err != nil {
		return out, err
	}
	*b = next
	return Reply{ID: uid(entry.UUID), Revision: b.revision}, nil
}
func flag(value bool) string {
	if value {
		return "yes"
	}
	return "no"
}
func marshal(v any) []byte {
	data, err := json.Marshal(v)
	if err != nil {
		return []byte("{}")
	}
	return data
}
