// Loopback fixture for native transport and installer smoke tests.
package main

import (
	"context"
	"fmt"
	"log"
	"net"
	"time"

	"google.golang.org/grpc"
	health "google.golang.org/grpc/health/grpc_health_v1"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/reflection"
)

type service struct {
	health.UnimplementedHealthServer
}

func (service) Check(ctx context.Context, req *health.HealthCheckRequest) (*health.HealthCheckResponse, error) {
	if req.Service == "slow" {
		select {
		case <-time.After(20 * time.Second):
		case <-ctx.Done():
			return nil, ctx.Err()
		}
	}
	if err := grpc.SetHeader(ctx, metadata.Pairs("x-test-service", "loopback")); err != nil {
		return nil, err
	}
	if err := grpc.SetTrailer(ctx, metadata.Pairs("x-test-complete", "yes")); err != nil {
		return nil, err
	}
	return &health.HealthCheckResponse{Status: health.HealthCheckResponse_SERVING}, nil
}

func main() {
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		log.Fatal(err)
	}
	server := grpc.NewServer()
	health.RegisterHealthServer(server, service{})
	reflection.Register(server)
	fmt.Printf("grpc://%s/grpc.health.v1.Health/Check\n", listener.Addr())
	time.AfterFunc(30*time.Minute, server.Stop)
	if err := server.Serve(listener); err != nil {
		log.Fatal(err)
	}
}
