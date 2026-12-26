package main

import (
	"bytes"
	"context"
	"crypto/tls"
	"encoding/binary"
	"encoding/json"
	"io"
	"net"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials"
	health "google.golang.org/grpc/health/grpc_health_v1"
	pb "google.golang.org/grpc/interop/grpc_testing"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/reflection"
	"google.golang.org/grpc/status"
)

type testServer struct {
	health.UnimplementedHealthServer
	pb.UnimplementedTestServiceServer
}

func (testServer) Check(ctx context.Context, req *health.HealthCheckRequest) (*health.HealthCheckResponse, error) {
	if req.Service == "slow" {
		<-ctx.Done()
		return nil, ctx.Err()
	}
	md, _ := metadata.FromIncomingContext(ctx)
	if len(md.Get("x-cliptools-proto")) != 0 {
		return nil, status.Error(codes.Internal, "internal path sent to server")
	}
	if err := grpc.SetHeader(ctx, metadata.MD{"trace-bin": md.Get("trace-bin")}); err != nil {
		return nil, err
	}
	if err := grpc.SetTrailer(ctx, metadata.MD{"reply": md.Get("test")}); err != nil {
		return nil, err
	}
	return &health.HealthCheckResponse{Status: health.HealthCheckResponse_SERVING}, nil
}

func (testServer) StreamingInputCall(stream grpc.ClientStreamingServer[pb.StreamingInputCallRequest, pb.StreamingInputCallResponse]) error {
	var n int32
	for {
		m, err := stream.Recv()
		if err == io.EOF {
			return stream.SendAndClose(&pb.StreamingInputCallResponse{AggregatedPayloadSize: n})
		}
		if err != nil {
			return err
		}
		n += int32(len(m.GetPayload().GetBody()))
	}
}

func (testServer) StreamingOutputCall(req *pb.StreamingOutputCallRequest, stream grpc.ServerStreamingServer[pb.StreamingOutputCallResponse]) error {
	for _, p := range req.ResponseParameters {
		if err := stream.Send(&pb.StreamingOutputCallResponse{Payload: &pb.Payload{Body: make([]byte, p.Size)}}); err != nil {
			return err
		}
	}
	return nil
}

func (testServer) FullDuplexCall(stream grpc.BidiStreamingServer[pb.StreamingOutputCallRequest, pb.StreamingOutputCallResponse]) error {
	for {
		m, err := stream.Recv()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		if err := stream.Send(&pb.StreamingOutputCallResponse{Payload: m.Payload}); err != nil {
			return err
		}
	}
}

func serve(t *testing.T, reflect, secure bool) string {
	t.Helper()
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	scheme := "grpc://"
	var options []grpc.ServerOption
	if secure {
		scheme = "grpcs://"
		fixture := httptest.NewTLSServer(nil)
		fixture.Close()
		options = append(options, grpc.Creds(credentials.NewTLS(&tls.Config{Certificates: fixture.TLS.Certificates})))
	}
	s := grpc.NewServer(options...)
	health.RegisterHealthServer(s, testServer{})
	pb.RegisterTestServiceServer(s, testServer{})
	if reflect {
		reflection.Register(s)
	}
	t.Cleanup(s.Stop)
	go s.Serve(l)
	return scheme + l.Addr().String()
}

func TestDiscoveryAndRPC(t *testing.T) {
	url := serve(t, true, false)
	for _, tc := range []struct{ path, body, expected string }{
		{"", "", "grpc.health.v1.Health"},
		{"/grpc.health.v1.Health", "", `"service":"string"`},
		{"/grpc.health.v1.Health/Check", "{}", "SERVING"},
		{"/grpc.testing.TestService/StreamingInputCall", `[{"payload":{"body":"YWI="}},{"payload":{"body":"Yw=="}}]`, `"aggregatedPayloadSize":3`},
		{"/grpc.testing.TestService/StreamingOutputCall", `{"responseParameters":[{"size":1},{"size":2}]}`, `"body":"AAA="`},
		{"/grpc.testing.TestService/StreamingOutputCall", "{}", "[]"},
		{"/grpc.testing.TestService/FullDuplexCall", `[{"payload":{"body":"YWI="}},{"payload":{"body":"Yw=="}}]`, `"body":"Yw=="`},
	} {
		t.Run(tc.path, func(t *testing.T) {
			var r response
			err := r.call(request{timeout: 3 * time.Second, url: url + tc.path, body: []byte(tc.body)})
			if err != nil {
				t.Fatal(err)
			}
			if !json.Valid(r.body) || !bytes.Contains(r.body, []byte(tc.expected)) {
				t.Errorf("unexpected body %s", r.body)
			}
		})
	}
}

func TestLocalSchemaAndWire(t *testing.T) {
	url := serve(t, false, false) + "/grpc.health.v1.Health/Check"
	file, err := filepath.Abs("testdata/health.proto")
	if err != nil {
		t.Fatal(err)
	}
	request := request{timeout: 3 * time.Second, url: url}
	var r response
	if err := r.call(request); status.Code(err) != codes.Unimplemented {
		t.Fatalf("missing reflection: %v", err)
	}
	request.headers = "X-Cliptools-Proto: " + file + "\r\nTest: received\r\nTrace-Bin: AQI=\r\n"
	if err := r.call(request); err != nil {
		t.Fatal(err)
	}
	encoded := r.encode(url, 42*time.Millisecond, nil)
	var frame [12]uint32
	if err := binary.Read(bytes.NewReader(encoded), binary.LittleEndian, &frame); err != nil {
		t.Fatal(err)
	}
	if frame[0] != uint32(codes.OK) || frame[4] != 42 || frame[8] != uint32(len(url)) ||
		frame[10] != uint32(len(r.body)) || len(encoded) != 48+int(frame[8]+frame[9]+frame[10]) ||
		!bytes.Contains(encoded, []byte("AQI=")) || !bytes.Contains(encoded, []byte("received")) || !bytes.Contains(encoded, []byte("SERVING")) {
		t.Fatalf("unexpected frame %v %q", frame, encoded)
	}
}

func TestTLSAndErrors(t *testing.T) {
	url := serve(t, true, true) + "/grpc.health.v1.Health/Check"
	req := request{url: url, timeout: 3 * time.Second}
	var r response
	if err := r.call(req); err == nil || !strings.Contains(err.Error(), "certificate") {
		t.Fatalf("untrusted certificate should fail: %v", err)
	}
	req.skipVerify = true
	if err := r.call(req); err != nil {
		t.Fatal(err)
	}
	req.body = []byte(`{"unknown":true}`)
	if err := r.call(req); status.Code(err) != codes.InvalidArgument {
		t.Fatal(err)
	}
	req.body = []byte(`{"service":"slow"}`)
	req.timeout = 150 * time.Millisecond
	if err := r.call(req); status.Code(err) != codes.DeadlineExceeded {
		t.Fatal(err)
	}
}

func TestSchemaImportBounds(t *testing.T) {
	root := t.TempDir()
	dir := filepath.Join(root, "sub")
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "outer.proto"), []byte(`syntax="proto3"; message Outer {}`), 0600); err != nil {
		t.Fatal(err)
	}
	file := filepath.Join(dir, "inner.proto")
	if err := os.WriteFile(file, []byte(`syntax="proto3"; import "../outer.proto"; message Nested { Outer o = 1; }`), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := compileFile(t.Context(), file); err == nil {
		t.Fatal("import escaped selected root")
	}
}
