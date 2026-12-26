package vault

import (
	"bufio"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"strings"
)

type tool struct{ name, description, required, optional string }

var tools = []tool{
	{secretList, "列出可用密钥的名称、字段、ID、绑定和库版本，不返回值。每页 32 条，page 从 0 开始。", "", "page"},
	{secretSearch, "按名称、类型或使用位置搜索，不搜索密钥原文。", "query", "page"},
	{projectSecrets, "列出指定项目的绑定，不返回值。", "project", "environment page"},
	{secretUsage, "查看条目绑定和本机最近一次取值或维护。", "id", ""},
	{secretGet, "返回指定字段明文。默认 Password，可选 UserName 或 Field.自定义名。只在确有需要时读取，勿在回复、日志或代码中打印。", "id", "field revision"},
	{secretSet, "使用最新库 revision。新增需 name、value。更新带 id，只修改提供的字段。自定义值使用 Field.字段名。值会经过 MCP 客户端。", "revision", "id name value field kind username notes"},
	{secretBind, "将某字段绑定到项目环境变量。不会修改文件或启动程序。", "revision id project environment variable", "field"},
	{secretUnbind, "解除指定绑定。", "revision id project environment variable", "field"},
	{secretArchive, "归档已无引用的记录，可在本机恢复。", "revision id", ""},
}

type object = map[string]any

func (t tool) schema() object {
	props := object{}
	for _, key := range strings.Fields(t.required + " " + t.optional) {
		if key == "page" {
			props[key] = object{"type": "integer", "minimum": 0}
		} else {
			props[key] = object{"type": "string"}
		}
	}
	schema := object{"type": "object", "properties": props, "additionalProperties": false}
	if t.required != "" {
		schema["required"] = strings.Fields(t.required)
	}
	return object{"name": t.name, "description": t.description, "inputSchema": schema}
}
func toolCall(name string, args json.RawMessage) (Reply, error) {
	if args == nil {
		args = json.RawMessage("{}")
	}
	for _, t := range tools {
		if t.name != name {
			continue
		}
		var fields map[string]json.RawMessage
		if json.Unmarshal(args, &fields) != nil || fields == nil {
			return Reply{}, errInput
		}
		for key, raw := range fields {
			if !strings.Contains(" "+t.required+" "+t.optional+" ", " "+key+" ") || strings.ContainsAny(key, " \t\n") || key == "" || string(raw) == "null" {
				return Reply{}, errInput
			}
		}
		for _, k := range strings.Fields(t.required) {
			if len(fields[k]) == 0 || string(fields[k]) == `""` {
				return Reply{}, errInput
			}
		}
		if name == secretSet {
			if raw, present := fields["value"]; present && string(raw) == `""` {
				return Reply{}, errInput
			}
			if _, present := fields["field"]; present && fields["value"] == nil {
				return Reply{}, errInput
			}
		}
		var r Request
		if !readStrict(args, &r) {
			return Reply{}, errInput
		}
		r.Op = t.name
		return call(envelope{Token: os.Getenv(envToken), Request: r})
	}
	return Reply{}, errInput
}

type rpcRequest struct {
	Version string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id"`
	Method  string          `json:"method"`
	Params  struct {
		Protocol string          `json:"protocolVersion"`
		Name     string          `json:"name"`
		Args     json.RawMessage `json:"arguments"`
	} `json:"params"`
}

type phase int

const (
	initial phase = iota
	negotiating
	ready
)

func (p *phase) rpc(data []byte) object {
	var q rpcRequest
	resp := object{"jsonrpc": "2.0", "id": nil}
	fail := func(code int, text string) object { resp["error"] = object{"code": code, "message": text}; return resp }
	if json.Unmarshal(data, &q) != nil || q.Version != "2.0" {
		return fail(-32600, "Invalid request")
	}
	if q.ID == nil {
		if q.Method == "notifications/initialized" && *p == negotiating {
			*p = ready
		}
		return nil
	}
	if q.ID[0] != '"' && q.ID[0] != '-' && (q.ID[0] < '0' || q.ID[0] > '9') {
		return fail(-32600, "Invalid id")
	}
	resp["id"] = q.ID
	switch {
	case q.Method == "initialize" && *p == initial:
		protocol := q.Params.Protocol
		switch protocol {
		case "2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25":
		default:
			protocol = "2025-11-25"
		}
		resp["result"] = object{"protocolVersion": protocol, "serverInfo": object{"name": "cliptools-vault", "version": "1.0.0"}, "capabilities": object{"tools": object{}}}
		*p = negotiating
	case q.Method == "ping":
		resp["result"] = object{}
	case *p != ready:
		return fail(-32600, "Initialize the session first")
	case q.Method == "tools/list":
		var list []object
		for _, t := range tools {
			list = append(list, t.schema())
		}
		resp["result"] = object{"tools": list}
	case q.Method == "tools/call":
		out, err := toolCall(q.Params.Name, q.Params.Args)
		text := string(marshal(out))
		if err != nil {
			text = err.Error()
		}
		resp["result"] = object{"content": []object{{"type": "text", "text": text}}, "isError": err != nil}
	default:
		return fail(-32601, "Unknown method")
	}
	return resp
}
func serveMCP(input io.Reader, output io.Writer) error {
	reader := bufio.NewScanner(input)
	reader.Buffer(make([]byte, 4096), maxMessage)
	encoder := json.NewEncoder(output)
	var p phase
	for reader.Scan() {
		if resp := p.rpc(reader.Bytes()); resp != nil {
			if err := encoder.Encode(resp); err != nil {
				return err
			}
		}
	}
	return reader.Err()
}

// The gRPC helper remains the only packaged Go executable. Its normal transport
// accepts no arguments. Management stdin is never routed to the public MCP mode.
func Main(args []string) int {
	var code int
	var err error
	switch args[0] {
	case "--vault-host":
		err = Host(os.Stdin, os.Stdout)
	case "--vault-mcp":
		err = serveMCP(os.Stdin, os.Stdout)
	case "run", "env":
		code, err = projectCommand(args)
	default:
		return 2
	}
	if err != nil {
		if args[0] == "run" || args[0] == "env" {
			fmt.Fprintln(os.Stderr, err)
		}
		if code == 0 {
			code = 1
		}
	}
	return code
}
