package main

import (
	"bytes"
	"context"
	"crypto/tls"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"

	"github.com/bufbuild/protocompile"
	"github.com/bufbuild/protocompile/linker"
	"github.com/jhump/protoreflect/v2/grpcreflect"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials"
	"google.golang.org/grpc/credentials/insecure"
	_ "google.golang.org/grpc/encoding/gzip"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/encoding/protojson"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	"google.golang.org/protobuf/types/dynamicpb"
)

var validKey = regexp.MustCompile(`^[a-z0-9._-]+$`)

func parseHeaders(headers string) (metadata.MD, string, error) {
	md := metadata.MD{}
	protoPath := ""
	for _, line := range strings.Split(headers, "\r\n") {
		if line == "" {
			continue
		}
		key, value, ok := strings.Cut(line, ":")
		key, value = strings.ToLower(key), strings.TrimSpace(value)
		if !ok || !validKey.MatchString(key) || strings.HasPrefix(key, "grpc-") {
			return nil, "", status.Error(codes.InvalidArgument, "Metadata 名只能用字母、数字、点、下划线和连字符，不能以 grpc- 开头")
		}
		switch key {
		case "x-cliptools-proto":
			if value == "" || protoPath != "" {
				return nil, "", status.Error(codes.InvalidArgument, "请指定一个 .proto 文件")
			}
			protoPath = value
			continue
		case "accept-encoding", "content-type", "user-agent", "te", "host":
			// These headers belong to the underlying HTTP/2 transport.
			continue
		}
		if strings.HasSuffix(key, "-bin") {
			binary, err := base64.StdEncoding.DecodeString(value)
			if err != nil {
				return nil, "", status.Error(codes.InvalidArgument, "以 -bin 结尾的 Metadata 需要 Base64 编码")
			}
			value = string(binary)
		}
		md.Append(key, value)
	}
	return md, protoPath, nil
}

func compileFile(ctx context.Context, filename string) (linker.File, error) {
	if !filepath.IsAbs(filename) || strings.HasPrefix(filepath.ToSlash(filename), "//") ||
		!strings.EqualFold(filepath.Ext(filename), ".proto") {
		return nil, status.Error(codes.InvalidArgument, "X-Cliptools-Proto 需要本机 .proto 绝对路径")
	}
	root, err := os.OpenRoot(filepath.Dir(filename))
	if err != nil {
		return nil, status.Error(codes.InvalidArgument, "无法打开 .proto 所在目录")
	}
	defer root.Close()
	resolver := &protocompile.SourceResolver{Accessor: func(path string) (io.ReadCloser, error) {
		// An imported schema must stay inside the selected schema's directory.
		if !strings.EqualFold(filepath.Ext(path), ".proto") {
			return nil, os.ErrInvalid
		}
		return root.Open(path)
	}}
	compiler := protocompile.Compiler{Resolver: protocompile.WithStandardImports(resolver)}
	files, err := compiler.Compile(ctx, filepath.Base(filename))
	if err != nil {
		return nil, status.Errorf(codes.InvalidArgument, ".proto 编译失败，请检查同目录的依赖文件。%v", err)
	}
	return files[0], nil
}

type typeResolver interface {
	protoregistry.MessageTypeResolver
	protoregistry.ExtensionTypeResolver
}

func (r *response) call(req request) error {
	u, err := url.Parse(req.url)
	if err != nil || (u.Scheme != "grpc" && u.Scheme != "grpcs") || u.Hostname() == "" ||
		u.User != nil || u.RawQuery != "" || u.Fragment != "" || u.RawPath != "" {
		return status.Error(codes.InvalidArgument, "请输入 grpc://主机:端口/包名.服务名/方法名，TLS 连接使用 grpcs://")
	}
	service, method, _ := strings.Cut(strings.Trim(u.Path, "/"), "/")
	name := protoreflect.FullName(service)
	if service != "" && !name.IsValid() || method != "" && !protoreflect.Name(method).IsValid() {
		return status.Error(codes.InvalidArgument, "请检查服务名和方法名，示例 grpc.health.v1.Health/Check")
	}
	md, protoFile, err := parseHeaders(req.headers)
	if err != nil {
		return err
	}
	ctx, cancel := context.WithTimeout(metadata.NewOutgoingContext(context.Background(), md), req.timeout)
	defer cancel()
	creds := insecure.NewCredentials()
	port := "80"
	if u.Scheme == "grpcs" {
		port = "443"
		creds = credentials.NewTLS(&tls.Config{InsecureSkipVerify: req.skipVerify})
	}
	if u.Port() != "" {
		port = u.Port()
	}
	conn, err := grpc.NewClient("passthrough:///"+net.JoinHostPort(u.Hostname(), port),
		grpc.WithTransportCredentials(creds), grpc.WithNoProxy(), grpc.WithDisableServiceConfig(),
		grpc.WithDisableRetry(), grpc.WithMaxHeaderListSize(128<<10))
	if err != nil {
		return status.Errorf(codes.Unavailable, "连接失败。%v", err)
	}
	defer conn.Close()
	var file protoreflect.FileDescriptor
	var types typeResolver
	if protoFile != "" {
		schema, err := compileFile(ctx, protoFile)
		if err != nil {
			return err
		}
		file, types = schema, linker.ResolverFromFile(schema)
	} else {
		client := grpcreflect.NewClientAuto(ctx, conn)
		defer client.Reset()
		if service == "" {
			names, err := client.ListServices()
			if err != nil {
				return reflectionError(err)
			}
			slices.Sort(names)
			r.body, err = json.Marshal(names)
			return err
		}
		file, err = client.FileContainingSymbol(name)
		if err != nil {
			return reflectionError(err)
		}
		types = client.AsResolver().AsTypeResolver()
	}
	services := file.Services()
	if service == "" {
		names := make([]protoreflect.FullName, services.Len())
		for i := range names {
			names[i] = services.Get(i).FullName()
		}
		r.body, err = json.Marshal(names)
		return err
	}
	svc := services.ByName(name.Name())
	if svc == nil || svc.FullName() != name {
		return status.Error(codes.NotFound, "未找到服务，请核对包名和服务名")
	}
	if method == "" {
		r.body, err = describe(svc)
		return err
	}
	desc := svc.Methods().ByName(protoreflect.Name(method))
	if desc == nil {
		return status.Error(codes.NotFound, "未找到方法，删除路径最后一段可查看该服务的方法列表")
	}
	return r.invoke(ctx, conn, "/"+service+"/"+method, desc, types, req.body)
}

func reflectionError(err error) error {
	if status.Code(err) == codes.Unimplemented {
		return status.Error(codes.Unimplemented, "服务未启用反射，请在 X-Cliptools-Proto 中填写本机 .proto 绝对路径")
	}
	if grpcreflect.IsElementNotFoundError(err) {
		return status.Error(codes.NotFound, "服务不存在，清空路径可查看可用服务")
	}
	return status.Errorf(status.Code(err), "gRPC 反射失败，可指定 X-Cliptools-Proto。%v", err)
}

func describe(svc protoreflect.ServiceDescriptor) ([]byte, error) {
	methods := svc.Methods()
	items := make([]map[string]any, methods.Len())
	for i := range items {
		m := methods.Get(i)
		fields := map[string]string{}
		input := m.Input().Fields()
		for j := 0; j < input.Len(); j++ {
			f := input.Get(j)
			kind := f.Kind().String()
			if f.Message() != nil {
				kind = string(f.Message().FullName())
			}
			if f.IsList() {
				kind = "repeated " + kind
			}
			if f.IsMap() {
				kind = fmt.Sprintf("map<%s,%s>", f.MapKey().Kind(), f.MapValue().Kind())
			}
			fields[f.JSONName()] = kind
		}
		items[i] = map[string]any{
			"path":  string(svc.FullName()) + "/" + string(m.Name()),
			"input": fields, "output": m.Output().FullName(),
			"clientStreaming": m.IsStreamingClient(), "serverStreaming": m.IsStreamingServer(),
		}
	}
	return json.Marshal(items)
}

func (r *response) invoke(ctx context.Context, conn *grpc.ClientConn, path string, method protoreflect.MethodDescriptor, types typeResolver, body []byte) error {
	if len(bytes.TrimSpace(body)) == 0 {
		body = []byte("{}")
	}
	messages := []json.RawMessage{body}
	if method.IsStreamingClient() && bytes.HasPrefix(bytes.TrimSpace(body), []byte("[")) {
		if err := json.Unmarshal(body, &messages); err != nil {
			return status.Error(codes.InvalidArgument, "客户端流请使用 JSON 数组")
		}
	}
	if len(messages) > 1024 {
		return status.Error(codes.ResourceExhausted, "客户端流最多发送 1024 条消息")
	}
	// Validate the entire batch before sending the first side-effecting message.
	in := make([]*dynamicpb.Message, len(messages))
	unmarshal := protojson.UnmarshalOptions{Resolver: types}
	for i, raw := range messages {
		in[i] = dynamicpb.NewMessage(method.Input())
		if err := unmarshal.Unmarshal(raw, in[i]); err != nil {
			return status.Errorf(codes.InvalidArgument, "请求消息 %d 与 .proto 不匹配。%v", i+1, err)
		}
	}
	marshal := protojson.MarshalOptions{Resolver: types, EmitDefaultValues: true}
	out := dynamicpb.NewMessage(method.Output())
	if !method.IsStreamingClient() && !method.IsStreamingServer() {
		if err := conn.Invoke(ctx, path, in[0], out, grpc.Header(&r.header), grpc.Trailer(&r.trailer)); err != nil {
			return err
		}
		var err error
		r.body, err = marshal.Marshal(out)
		return err
	}
	stream, err := conn.NewStream(ctx, &grpc.StreamDesc{ClientStreams: method.IsStreamingClient(), ServerStreams: method.IsStreamingServer()}, path)
	if err != nil {
		return err
	}
	// Bidirectional calls must drain replies while sending, or flow control can block both sides.
	sent := make(chan error, 1)
	go func() {
		for _, m := range in {
			if err := stream.SendMsg(m); err != nil {
				sent <- err
				return
			}
		}
		sent <- stream.CloseSend()
	}()
	defer func() { r.trailer = stream.Trailer() }()
	r.header, err = stream.Header()
	if err != nil {
		return err
	}
	results := []json.RawMessage{}
	size := 2
	for {
		err := stream.RecvMsg(out)
		if errors.Is(err, io.EOF) {
			break
		}
		if err != nil {
			if len(results) != 0 {
				r.partial = results
			}
			return err
		}
		buf, err := marshal.Marshal(out)
		if err != nil {
			return err
		}
		size += len(buf) + 1
		if size > maxBody || len(results) >= 1024 {
			return status.Error(codes.ResourceExhausted, "服务端流超过 4 MiB 或 1024 条消息，已停止接收")
		}
		results = append(results, buf)
	}
	if err := <-sent; err != nil && !errors.Is(err, io.EOF) {
		return err
	}
	if !method.IsStreamingServer() && len(results) == 1 {
		r.body = results[0]
		return nil
	}
	r.body, err = json.Marshal(results)
	return err
}
