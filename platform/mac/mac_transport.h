#pragma once
#import "mac_common.h"
#include <stdatomic.h>

enum {
    CT_BODY_LIMIT = 4 * 1024 * 1024,
    CT_REQUEST_OK = 0,
    CT_REQUEST_FAILED = -1,
    CT_REQUEST_TIMEOUT = -2,
    CT_CONNECT_FAILED = -3,
    CT_CERTIFICATE_FAILED = -4,
    CT_REDIRECT_LIMIT = -5,
    CT_REQUEST_CANCELLED = -7
};

// The UI submits one job at a time. Only cancellation crosses threads before
// the worker publishes its final state. All buffers are copies of Blood slices.
@interface CTRequest : NSObject {
@public
    atomic_bool cancelled;
}
@property(copy) NSString *method;
@property(copy) NSString *url;
@property(copy) NSString *headers;
@property(strong) NSData *body;
@property BOOL follow;
@property BOOL insecure;
@property uint32_t timeoutMS;
@property(strong) NSData *result;
@property(strong) NSData *error;
@property int32_t code;
- (void)fail:(int32_t)code message:(NSString *)message;
@end

void ct_mac_grpc(CTRequest *request);

static inline NSString *transport_string(const uint8_t *bytes, uint64_t length) {
    if (bytes && length && memchr(bytes, 0, length)) return nil;
    return ct_string(bytes, length);
}
