// One native gRPC session per request. Only the parent owns the pipes.
package main

import (
	"bytes"
	"cliptools/grpc/updater"
	"cliptools/grpc/vault"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"maps"
	"os"
	"runtime"
	"slices"
	"strings"
	"time"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"
)

const maxBody = 4 << 20

type request struct {
	timeout      time.Duration
	skipVerify   bool
	url, headers string
	body         []byte
}

func readRequest(input io.Reader) (request, error) {
	// See platform/grpc_frame.h. Lengths count bytes, timeout counts milliseconds.
	var h struct{ TimeoutMS, SkipVerify, URL, Headers, Body uint32 }
	if err := binary.Read(input, binary.LittleEndian, &h); err != nil {
		return request{}, err
	}
	if h.TimeoutMS < 100 || h.TimeoutMS > 300000 || h.SkipVerify > 1 ||
		h.URL > 65536 || h.Headers > 1<<20 || h.Body > maxBody {
		return request{}, fmt.Errorf("invalid request size or timeout")
	}
	data := make([]byte, h.URL+h.Headers+h.Body)
	if _, err := io.ReadFull(input, data); err != nil {
		return request{}, err
	}
	return request{time.Duration(h.TimeoutMS) * time.Millisecond, h.SkipVerify != 0,
		string(data[:h.URL]), string(data[h.URL : h.URL+h.Headers]), data[h.URL+h.Headers:]}, nil
}

type response struct {
	header, trailer metadata.MD
	body            []byte
	partial         []json.RawMessage
}

func (r response) encode(url string, elapsed time.Duration, err error) []byte {
	st := status.Convert(err)
	if err != nil {
		failure := map[string]any{"code": st.Code(), "status": st.Code().String(), "message": st.Message()}
		if details := st.Proto().GetDetails(); len(details) != 0 {
			failure["details"] = details
		}
		if len(r.partial) != 0 {
			failure["partialReplies"] = r.partial
		}
		r.body, _ = json.Marshal(failure)
	}
	if len(r.body) > maxBody {
		st = status.New(codes.ResourceExhausted, "response too large")
		r.body = []byte(`{"message":"gRPC 响应超过 4 MiB，已停止接收"}`)
	}
	headers := []byte{}
	count := uint32(0)
	add := func(name, value string) {
		count++
		for _, field := range []string{name, value} {
			headers = binary.LittleEndian.AppendUint32(headers, uint32(len(field)))
			headers = append(headers, field...)
		}
	}
	add("grpc-status", fmt.Sprintf("%d %s", st.Code(), st.Code()))
	appendMD := func(prefix string, md metadata.MD) {
		for _, name := range slices.Sorted(maps.Keys(md)) {
			for _, value := range md[name] {
				if strings.HasSuffix(name, "-bin") {
					value = base64.StdEncoding.EncodeToString([]byte(value))
				}
				add(prefix+name, value)
			}
		}
	}
	appendMD("", r.header)
	appendMD("trailer.", r.trailer)
	// Same response layout as win_http.c, with the original gRPC status code.
	out := bytes.NewBuffer(make([]byte, 0, 48+len(url)+len(headers)+len(r.body)))
	binary.Write(out, binary.LittleEndian, [4]uint32{uint32(st.Code()), 0, 0, count})
	binary.Write(out, binary.LittleEndian, [2]uint64{uint64(elapsed.Milliseconds()), uint64(len(r.body))})
	binary.Write(out, binary.LittleEndian, [4]uint32{uint32(len(url)), uint32(len(headers)), uint32(len(r.body)), 0})
	out.WriteString(url)
	out.Write(headers)
	out.Write(r.body)
	return out.Bytes()
}

func main() {
	if len(os.Args) == 2 && os.Args[1] == "--desktop-update" {
		os.Exit(updater.Run())
	}
	if len(os.Args) > 1 {
		// The Linux helper only serves a single framed gRPC request.
		if runtime.GOOS == "linux" {
			os.Exit(1)
		}
		os.Exit(vault.Main(os.Args[1:]))
	}
	req, err := readRequest(os.Stdin)
	if err != nil {
		os.Exit(1)
	}
	start := time.Now()
	var reply response
	err = reply.call(req)
	if _, err := os.Stdout.Write(reply.encode(req.url, time.Since(start), err)); err != nil {
		os.Exit(1)
	}
}
