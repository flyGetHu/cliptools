package vault

import (
	"bytes"
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
	"net"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestSessionLifecycle(t *testing.T) {
	t.Setenv("CLIPTOOLS_DATA_DIR", t.TempDir())
	t.Setenv(envToken, sample())
	var p phase
	for i, step := range []struct {
		request string
		next    phase
		code    int
	}{
		{`null`, initial, -32600},
		{`{"jsonrpc":"2.0","method":"notifications/initialized"}`, initial, 0},
		{`{"jsonrpc":"2.0","method":"tools/list","id":1}`, initial, -32600},
		{`{"jsonrpc":"2.0","method":"ping","id":false}`, initial, -32600},
		{`{"jsonrpc":"2.0","method":"ping","id":1}`, initial, 0},
		{`{"jsonrpc":"2.0","method":"initialize","id":"client","params":{"protocolVersion":"2025-06-18"}}`, negotiating, 0},
		{`{"jsonrpc":"2.0","method":"initialize","id":2}`, negotiating, -32600},
		{`{"jsonrpc":"2.0","method":"tools/call","id":3}`, negotiating, -32600},
		{`{"jsonrpc":"2.0","method":"notifications/initialized"}`, ready, 0},
		{`{"jsonrpc":"2.0","method":"tools/list","id":4}`, ready, 0},
		{`{"jsonrpc":"2.0","method":"authorize","id":5}`, ready, -32601},
		{`{"jsonrpc":"2.0","method":"tools/call","params":{"name":"secret_set"}}`, ready, 0},
	} {
		resp := p.rpc([]byte(step.request))
		if p != step.next {
			t.Fatalf("step %d: phase %d", i, p)
		}
		if step.code != 0 {
			if err, ok := resp["error"].(object); !ok || err["code"] != step.code {
				t.Fatalf("step %d: wrong error", i)
			}
		} else if !strings.Contains(step.request, `"id"`) {
			if resp != nil {
				t.Fatalf("step %d: notification produced output", i)
			}
		} else if resp["result"] == nil {
			t.Fatalf("step %d: no result", i)
		}
	}
	for _, test := range []struct{ name, args string }{
		{"authorize", `{}`}, {"unlock", `{}`}, {cliOp, `{}`}, {"save_request", `{}`},
		{secretGet, `{"id":"a","personal":true}`}, {secretGet, `{"id":"a","op":"authorize"}`},
		{secretList, `{"page":null}`}, {secretList, `[]`}, {secretGet, `{"id":""}`},
		{secretSet, `{"value":"x"}`}, {secretSet, `{"revision":"x","value":""}`},
		{secretSet, `{"revision":"x","field":"Password"}`},
	} {
		if _, err := toolCall(test.name, json.RawMessage(test.args)); !errors.Is(err, errInput) {
			t.Errorf("%s: invalid input reached the host", test.name)
		}
	}
	var out bytes.Buffer
	if err := serveMCP(strings.NewReader(strings.Repeat("x", maxMessage+1)), &out); err == nil || out.Len() != 0 {
		t.Fatal("oversized MCP input accepted")
	}
	if err := serveMCP(strings.NewReader(`{"jsonrpc":"2.0","method":"ping","id":1}`), io.MultiWriter(&out, brokenWriter{})); err == nil {
		t.Fatal("ignored closed MCP output")
	}
}

func TestMCPStream(t *testing.T) {
	t.Setenv("CLIPTOOLS_DATA_DIR", t.TempDir())
	token := sample()
	t.Setenv(envToken, token)
	in := strings.NewReader(`{"jsonrpc":"2.0","id":"a","method":"initialize","params":{"protocolVersion":"2025-06-18"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":"b","method":"tools/list"}
{"jsonrpc":"2.0","id":"c","method":"tools/call","params":{"name":"save_request","arguments":{}}}
{"jsonrpc":"2.0","id":"d","method":"tools/call","params":{"name":"secret_list","arguments":{}}}
`)
	var out bytes.Buffer
	if err := serveMCP(in, &out); err != nil || strings.Contains(out.String(), token) {
		t.Fatal("invalid stdio stream or credential disclosure")
	}
	decoder := json.NewDecoder(&out)
	for _, id := range []string{"a", "b", "c", "d"} {
		var msg struct {
			ID     string
			Result struct {
				ProtocolVersion string
				Tools           []struct{ Name string }
				IsError         bool
			}
		}
		if err := decoder.Decode(&msg); err != nil || msg.ID != id {
			t.Fatal("unexpected reply order or notification output")
		}
		switch id {
		case "a":
			if msg.Result.ProtocolVersion != "2025-06-18" {
				t.Fatal("negotiation failed")
			}
		case "b":
			if len(msg.Result.Tools) != len(tools) {
				t.Fatal("missing tools")
			}
			for _, tool := range msg.Result.Tools {
				if !agentTool(tool.Name) {
					t.Fatal("unexpected tool exposed")
				}
			}
		default:
			if !msg.Result.IsError {
				t.Fatal("API tool or unconnected call succeeded")
			}
		}
	}
	if decoder.Decode(new(any)) != io.EOF {
		t.Fatal("unexpected trailing reply")
	}
}

type brokenWriter struct{}

func (brokenWriter) Write([]byte) (int, error) { return 0, io.ErrClosedPipe }

// Drive the actual desktop control channel and loopback socket without ever
// enabling vault command-line modes on a Linux production build.
type hostSession struct {
	t    *testing.T
	in   *io.PipeWriter
	out  *io.PipeReader
	done chan error
}

func startHost(t *testing.T, root string) *hostSession {
	t.Helper()
	t.Setenv("CLIPTOOLS_DATA_DIR", root)
	t.Setenv(envToken, "")
	in, w := io.Pipe()
	r, out := io.Pipe()
	h := &hostSession{t, w, r, make(chan error, 1)}
	go func() {
		err := Host(in, out)
		in.CloseWithError(err)
		out.CloseWithError(err)
		h.done <- err
	}()
	t.Cleanup(h.close)
	h.owner(Request{Op: "status"})
	return h
}
func (h *hostSession) close() {
	if h.in == nil {
		return
	}
	h.in.Close()
	h.in = nil
	h.out.Close()
	select {
	case err := <-h.done:
		if err != nil {
			h.t.Error(err)
		}
	case <-time.After(5 * time.Second):
		h.t.Error("control EOF did not stop the host")
	}
}
func (h *hostSession) owner(r Request) Reply {
	h.t.Helper()
	if err := json.NewEncoder(h.in).Encode(r); err != nil {
		h.t.Fatal(err)
	}
	var n uint32
	if err := binary.Read(h.out, binary.LittleEndian, &n); err != nil || n == 0 || n > maxMessage {
		h.t.Fatal("control frame", err)
	}
	data := make([]byte, n)
	var result Reply
	if _, err := io.ReadFull(h.out, data); err != nil || json.Unmarshal(data, &result) != nil || result.Error != "" {
		h.t.Fatalf("management operation %s failed", r.Op)
	}
	return result
}

func readFile(t *testing.T, path string) []byte {
	t.Helper()
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	return data
}

func TestHostAuthorizationAndCleanup(t *testing.T) {
	root := t.TempDir()
	h := startHost(t, root)
	endpoint := filepath.Join(root, "vault-device", "endpoint")
	address := string(readFile(t, endpoint))
	created := h.owner(Request{Op: "create", Value: sample()})
	token := h.owner(Request{Op: "authorize"}).Value
	value := sample()
	set := Request{Op: secretSet, Name: "synthetic", Value: value, Revision: created.Revision}
	before := readFile(t, created.Path)
	checkDenied := func(q envelope) {
		t.Helper()
		if reply, err := call(q); err == nil || reply.Value != "" || len(reply.Variables) != 0 {
			t.Fatalf("%s was not denied", q.Request.Op)
		}
		if !bytes.Equal(before, readFile(t, created.Path)) {
			t.Fatal("rejected operation changed the vault")
		}
	}
	for _, q := range []envelope{{Request: set}, {Token: sample(), Request: set},
		{token, Request{Op: "authorize"}}, {token, Request{Op: "unlock"}}, {token, Request{Op: "map"}},
		{token, Request{Op: secretSet, Personal: new(true), Revision: created.Revision, Name: "denied", Value: value}}} {
		checkDenied(q)
	}
	if _, err := os.Stat(created.Path + ".bak"); !os.IsNotExist(err) {
		t.Fatal("denied write created a backup")
	}
	t.Setenv(envToken, token)
	args := json.RawMessage(marshal(object{"revision": set.Revision, "name": set.Name, "value": set.Value}))
	saved, err := toolCall(secretSet, args)
	if err != nil || saved.ID == "" || saved.Revision == created.Revision {
		t.Fatal("authorized write failed", err)
	}
	before = readFile(t, created.Path)
	checkDenied(envelope{token, set}) // stale revision
	if bytes.Contains(before, []byte(value)) || bytes.Contains(readFile(t, filepath.Join(root, "vault-device", "settings.json")), []byte(token)) {
		t.Fatal("sensitive data persisted outside its protected field")
	}
	// Keep the same initialized MCP session across revocation and reauthorization.
	var p phase
	p.rpc([]byte(`{"jsonrpc":"2.0","id":1,"method":"initialize"}`))
	p.rpc([]byte(`{"jsonrpc":"2.0","method":"notifications/initialized"}`))
	get := marshal(object{"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": object{"name": secretGet, "arguments": object{"id": saved.ID}}})
	expect := func(denied bool) {
		t.Helper()
		result := p.rpc(get)["result"].(object)
		if result["isError"] != denied || bytes.Contains(marshal(result), []byte(value)) == denied {
			t.Fatal("MCP access did not match current grant")
		}
	}
	expect(false)
	h.owner(Request{Op: "revoke"})
	expect(true)
	other := h.owner(Request{Op: "authorize"}).Value
	expect(true)
	t.Setenv(envToken, other)
	expect(false)
	h.owner(Request{Op: secretSet, ID: saved.ID, Revision: saved.Revision, Personal: new(true)})
	before = readFile(t, created.Path)
	expect(true)
	h.owner(Request{Op: "lock"})
	checkDenied(envelope{other, Request{Op: secretList}})
	// Even an already-accepted, incomplete RPC must stop when the control pipe closes.
	waiting, err := dialLocal(address)
	if err != nil {
		t.Fatal(err)
	}
	defer waiting.Close()
	waiting.SetDeadline(time.Now().Add(3 * time.Second))
	if _, err = waiting.Write([]byte("{")); err != nil {
		t.Fatal(err)
	}
	h.close()
	var buf [1]byte
	if n, err := waiting.Read(buf[:]); n != 0 || err == nil || errors.Is(err, os.ErrDeadlineExceeded) {
		t.Fatal("unfinished connection survived owner EOF")
	}
	if _, err := os.Stat(endpoint); !os.IsNotExist(err) {
		t.Fatal("stale endpoint")
	}
	if c, err := dialLocal(address); err == nil {
		c.Close()
		t.Fatal("listener survived control EOF")
	}
	checkDenied(envelope{other, Request{Op: secretList}})
}

func TestConnectionRejectsInvalidInput(t *testing.T) {
	for i, data := range []string{`{"request":`, `{"request":{"op":"secret_list","unknown":1}}`,
		`{"request":{"op":"secret_list"}} {}`, strings.Repeat(" ", maxMessage) + `{}`} {
		serverEnd, client := net.Pipe()
		done := make(chan struct{})
		go func() { serveConnection(serverEnd, &server{}); close(done) }()
		client.SetDeadline(time.Now().Add(2 * time.Second))
		_, _ = client.Write([]byte(data + "\n"))
		var buf [1]byte
		n, err := client.Read(buf[:])
		client.Close()
		if n != 0 || err == nil || errors.Is(err, os.ErrDeadlineExceeded) {
			t.Errorf("invalid envelope %d was dispatched or blocked", i)
		}
		select {
		case <-done:
		case <-time.After(time.Second):
			t.Fatal("connection not closed")
		}
	}
}

func TestControlFailureCleansEndpoint(t *testing.T) {
	root := t.TempDir()
	t.Setenv("CLIPTOOLS_DATA_DIR", root)
	if err := Host(strings.NewReader("{\n"), brokenWriter{}); !errors.Is(err, io.ErrClosedPipe) {
		t.Fatal("missing output error")
	}
	if _, err := os.Stat(filepath.Join(root, "vault-device", "endpoint")); !os.IsNotExist(err) {
		t.Fatal("endpoint left after output failure")
	}
}
