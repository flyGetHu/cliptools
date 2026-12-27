package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"io"
	"os"
	"testing"
	"testing/iotest"
	"time"
)

// The native encoder test consumes the same fixed bytes. Do not regenerate them
// from either implementation when changing a transport adapter.
func TestReadRequestFrames(t *testing.T) {
	raw, err := os.ReadFile("testdata/request_frames.txt")
	if err != nil {
		t.Fatal(err)
	}
	var cases []struct {
		Name, URL, Headers, Body, Hex string
		MS, Skip                      int
	}
	if err := json.Unmarshal(raw, &cases); err != nil || len(cases) < 4 {
		t.Fatal("missing gRPC frame fixtures", err)
	}
	for _, tc := range cases {
		t.Run(tc.Name, func(t *testing.T) {
			frame, err := hex.DecodeString(tc.Hex)
			if err != nil {
				t.Fatal(err)
			}
			reader := bytes.NewReader(frame)
			req, err := readRequest(iotest.OneByteReader(reader))
			if err != nil || reader.Len() != 0 || req.timeout != time.Duration(tc.MS)*time.Millisecond ||
				req.skipVerify != (tc.Skip == 1) || req.url != tc.URL || req.headers != tc.Headers ||
				string(req.body) != tc.Body {
				t.Fatal("request fields do not match the frame", err)
			}
			for i := 0; i < len(frame); i++ {
				if _, err := readRequest(bytes.NewReader(frame[:i])); err == nil {
					t.Fatalf("accepted %d of %d bytes", i, len(frame))
				}
			}
		})
	}
}

func TestReadRequestLimits(t *testing.T) {
	header := [5]uint32{300000, 1, 65536, 1 << 20, 4 << 20}
	encode := func(fields [5]uint32) *bytes.Buffer {
		data := new(bytes.Buffer)
		if err := binary.Write(data, binary.LittleEndian, fields); err != nil {
			t.Fatal(err)
		}
		return data
	}
	buf := encode(header)
	for i, n := range header[2:] {
		buf.Write(bytes.Repeat([]byte{byte('A' + i)}, int(n)))
	}
	req, err := readRequest(buf)
	if err != nil || len(req.url) != 65536 || req.url[65535] != 'A' ||
		len(req.headers) != 1<<20 || req.headers[0] != 'B' || len(req.body) != maxBody || req.body[maxBody-1] != 'C' {
		t.Fatal("limit-sized frame did not round trip", err)
	}
	for _, field := range []struct {
		index   int
		invalid uint32
	}{
		{0, 99}, {0, 300001}, {1, 2}, {2, 65537}, {3, 1<<20 + 1}, {4, 4<<20 + 1}, {4, ^uint32(0)},
	} {
		bad := header
		bad[field.index] = field.invalid
		input := encode(bad)
		input.WriteByte(1)
		if _, err := readRequest(input); err == nil || err == io.ErrUnexpectedEOF || input.Len() != 1 {
			t.Errorf("invalid field %d was not rejected before payload", field.index)
		}
	}
}
