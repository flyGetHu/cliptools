#import "mac_transport.h"

enum { WS_IDLE, WS_CONNECTING, WS_OPEN, WS_CLOSING };
enum { QUEUE_COUNT = 128, QUEUE_BYTES = 2 * CT_BODY_LIMIT + QUEUE_COUNT };

@interface CTSocket : NSObject <NSURLSessionWebSocketDelegate>
@property(strong) NSURLSession *session;
@property(strong) NSURLSessionWebSocketTask *task;
@property(strong) NSMutableArray<NSString *> *outgoing;
@property NSUInteger queuedBytes;
@property uint32_t timeoutMS;
@property BOOL insecure;
@property int32_t state;
@property uint64_t timer;
- (void)armTimeout:(uint32_t)milliseconds;
- (void)sendNext;
- (void)receive;
- (void)finish:(char)kind message:(NSString *)message;
@end

// Commands and callbacks share a serial queue. A late callback from a previous
// session must never change a newly connected socket or acknowledge its data.
static CTSocket *active;
static NSMutableArray<NSData *> *events;
static NSUInteger eventBytes;
static BOOL stopped;

static dispatch_queue_t socket_queue(void) {
    static dispatch_once_t once;
    static dispatch_queue_t queue;
    dispatch_once(&once, ^{
        queue = dispatch_queue_create("com.flygethu.cliptools.websocket", DISPATCH_QUEUE_SERIAL);
        events = [NSMutableArray array];
    });
    return queue;
}

static void enqueue(char kind, NSData *payload) {
    NSMutableData *event = [NSMutableData dataWithBytes:&kind length:1];
    [event appendData:payload];
    [events addObject:event];
    eventBytes += event.length;
}

static NSString *failure_message(NSError *error) {
    switch (error.code) {
        case NSURLErrorTimedOut: return @"请求超时，请检查服务状态或增加超时时间";
        case NSURLErrorCannotFindHost: return @"无法解析服务器名称";
        case NSURLErrorCannotConnectToHost: return @"无法连接，请检查服务地址和端口";
        case NSURLErrorSecureConnectionFailed:
        case NSURLErrorServerCertificateHasBadDate:
        case NSURLErrorServerCertificateUntrusted:
        case NSURLErrorServerCertificateHasUnknownRoot:
        case NSURLErrorServerCertificateNotYetValid: return @"TLS 握手失败，请检查服务器证书";
        case NSURLErrorDataLengthExceedsMaximum: return @"单条消息超过 4 MiB，已断开连接";
        default: return [NSString stringWithFormat:@"WebSocket 连接失败或意外中断 (%ld)", (long)error.code];
    }
}

@implementation CTSocket
- (void)finish:(char)kind message:(NSString *)message {
    if (self != active) return;
    if (!stopped) {
        if (self.outgoing.count) enqueue('E', [@"存在未确认发送的消息" dataUsingEncoding:NSUTF8StringEncoding]);
        enqueue(kind, [message dataUsingEncoding:NSUTF8StringEncoding]);
    }
    active = nil;
    [self.session invalidateAndCancel];
    self.session = nil;
    self.task = nil;
    self.outgoing = nil;
}

- (BOOL)emit:(char)kind message:(NSString *)message {
    NSData *payload = [message dataUsingEncoding:NSUTF8StringEncoding];
    if (events.count >= QUEUE_COUNT || eventBytes + payload.length + 1 > QUEUE_BYTES) {
        [self finish:'E' message:@"消息积压过多，已断开连接"];
        return NO;
    }
    enqueue(kind, payload);
    return YES;
}

- (void)armTimeout:(uint32_t)milliseconds {
    uint64_t timer = ++self.timer;
    __weak CTSocket *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, milliseconds * NSEC_PER_MSEC), socket_queue(), ^{
        CTSocket *socket = weakSelf;
        if (!socket || socket != active || socket.timer != timer) return;
        if (socket.state == WS_CLOSING) [socket finish:'C' message:@"已断开连接"];
        else [socket finish:'E' message:@"请求超时，请检查服务状态或增加超时时间"];
    });
}

- (void)sendNext {
    if (!self.outgoing.count || self.state != WS_OPEN) return;
    NSString *text = self.outgoing.firstObject;
    NSURLSessionWebSocketMessage *message = [[NSURLSessionWebSocketMessage alloc] initWithString:text];
    [self armTimeout:self.timeoutMS];
    [self.task sendMessage:message completionHandler:^(NSError *error) {
        dispatch_async(socket_queue(), ^{
            if (self != active || self.state != WS_OPEN) return;
            if (error) {
                [self finish:'E' message:failure_message(error)];
                return;
            }
            self.timer++;
            self.queuedBytes -= [text lengthOfBytesUsingEncoding:NSUTF8StringEncoding] + 1;
            [self.outgoing removeObjectAtIndex:0];
            if ([self emit:'S' message:text]) [self sendNext];
        });
    }];
}

- (void)receive {
    [self.task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage *message, NSError *error) {
        dispatch_async(socket_queue(), ^{
            if (self != active || self.state != WS_OPEN) return;
            if (error) {
                if (self.task.closeCode == NSURLSessionWebSocketCloseCodeNormalClosure)
                    [self finish:'C' message:@"服务器关闭了连接"];
                else [self finish:'E' message:failure_message(error)];
                return;
            }
            NSString *text = message.string;
            if (message.type == NSURLSessionWebSocketMessageTypeData) {
                text = [NSString stringWithFormat:@"[二进制消息 · %lu 字节]", (unsigned long)message.data.length];
            }
            if ([self emit:'R' message:text]) [self receive];
        });
    }];
}

- (void)URLSession:(NSURLSession *)session webSocketTask:(NSURLSessionWebSocketTask *)task
    didOpenWithProtocol:(NSString *)protocol {
    dispatch_async(socket_queue(), ^{
        if (self != active || self.state != WS_CONNECTING) return;
        self.timer++;
        self.state = WS_OPEN;
        if ([self emit:'O' message:@"已连接"]) [self receive];
    });
}

- (void)URLSession:(NSURLSession *)session webSocketTask:(NSURLSessionWebSocketTask *)task
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code reason:(NSData *)reason {
    dispatch_async(socket_queue(), ^{
        if (self != active) return;
        NSString *detail = ct_string(reason.bytes, reason.length) ?: @"";
        NSString *message = [NSString stringWithFormat:@"服务器关闭了连接 (%ld) %@", (long)code, detail];
        [self finish:'C' message:self.state == WS_CLOSING ? @"已断开连接" : message];
    });
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error {
    dispatch_async(socket_queue(), ^{
        if (self != active) return;
        if (!error || self.state == WS_CLOSING) {
            [self finish:'C' message:@"已断开连接"];
        } else if (self.state == WS_CONNECTING && [task.response isKindOfClass:NSHTTPURLResponse.class]) {
            NSInteger status = ((NSHTTPURLResponse *)task.response).statusCode;
            [self finish:'E' message:[NSString stringWithFormat:@"WebSocket 握手失败，服务器返回 HTTP %ld", (long)status]];
        } else {
            [self finish:'E' message:failure_message(error)];
        }
    });
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response newRequest:(NSURLRequest *)request
    completionHandler:(void (^)(NSURLRequest *))completionHandler {
    completionHandler(nil);
}

- (void)URLSession:(NSURLSession *)session didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
    completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))completionHandler {
    NSURLProtectionSpace *space = challenge.protectionSpace;
    if (self.insecure && [space.authenticationMethod isEqualToString:NSURLAuthenticationMethodServerTrust]
        && space.serverTrust) {
        completionHandler(NSURLSessionAuthChallengeUseCredential, [NSURLCredential credentialForTrust:space.serverTrust]);
    } else {
        completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
    }
}
@end

int32_t ct_ws_connect(const uint8_t *url, uint64_t urlLen, const uint8_t *headers, uint64_t headersLen,
                      uint32_t timeoutMS, uint32_t insecure) {
    if (urlLen < 6 || urlLen > 32768 || headersLen > 65536 || timeoutMS < 100 || timeoutMS > 300000) return 0;
    @autoreleasepool {
        NSString *urlString = transport_string(url, urlLen);
        NSString *fields = transport_string(headers, headersLen);
        if (!urlString || !fields) return 0;
        NSURL *endpoint = [NSURL URLWithString:urlString];
        NSString *scheme = endpoint.scheme.lowercaseString;
        if (!endpoint.host.length || endpoint.user || endpoint.password || endpoint.fragment ||
            (![scheme isEqualToString:@"ws"] && ![scheme isEqualToString:@"wss"])) return 0;
        NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:endpoint];
        for (NSString *line in [fields componentsSeparatedByString:@"\r\n"]) {
            if (!line.length) continue;
            NSRange separator = [line rangeOfString:@":"];
            if (!separator.location || separator.location == NSNotFound ||
                [line rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].length) return 0;
            NSString *name = [line substringToIndex:separator.location];
            NSString *value = [[line substringFromIndex:separator.location + 1]
                stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
            [request addValue:value forHTTPHeaderField:name];
        }
        __block BOOL started = NO;
        dispatch_sync(socket_queue(), ^{
            if (active || stopped || events.count >= QUEUE_COUNT) return;
            CTSocket *socket = [CTSocket new];
            socket.outgoing = [NSMutableArray array];
            socket.state = WS_CONNECTING;
            socket.timeoutMS = timeoutMS;
            socket.insecure = insecure != 0;
            NSURLSessionConfiguration *config = NSURLSessionConfiguration.ephemeralSessionConfiguration;
            config.HTTPCookieStorage = nil;
            config.HTTPShouldSetCookies = NO;
            config.URLCredentialStorage = nil;
            config.URLCache = nil;
            config.connectionProxyDictionary = @{};
            socket.session = [NSURLSession sessionWithConfiguration:config delegate:socket delegateQueue:nil];
            socket.task = [socket.session webSocketTaskWithRequest:request];
            socket.task.maximumMessageSize = CT_BODY_LIMIT;
            active = socket;
            [socket armTimeout:timeoutMS];
            [socket.task resume];
            started = YES;
        });
        return started;
    }
}

int32_t ct_ws_send(const uint8_t *bytes, uint64_t len) {
    if (len > CT_BODY_LIMIT || (len && !bytes)) return 0;
    NSString *text = ct_string(bytes, len);
    if (!text) return 0;
    __block BOOL accepted = NO;
    dispatch_sync(socket_queue(), ^{
        if (active.state != WS_OPEN || active.outgoing.count >= QUEUE_COUNT ||
            active.queuedBytes + len + 1 > QUEUE_BYTES) return;
        [active.outgoing addObject:text];
        active.queuedBytes += len + 1;
        if (active.outgoing.count == 1) [active sendNext];
        accepted = YES;
    });
    return accepted;
}

int32_t ct_ws_status(void) {
    __block int32_t state;
    dispatch_sync(socket_queue(), ^{ state = active ? active.state : WS_IDLE; });
    return state;
}

uint64_t ct_ws_event_len(void) {
    __block uint64_t len;
    dispatch_sync(socket_queue(), ^{ len = events.firstObject.length; });
    return len;
}

uint64_t ct_ws_event_read(uint8_t *out, uint64_t cap) {
    __block NSData *event;
    dispatch_sync(socket_queue(), ^{
        if (out && events.count && events.firstObject.length <= cap) {
            event = events.firstObject;
            [events removeObjectAtIndex:0];
            eventBytes -= event.length;
        }
    });
    if (event) {
        memcpy(out, event.bytes, event.length);
        if (*out == 'E') ct_mac_event("websocket_error");
    }
    return event.length;
}

void ct_ws_close(void) {
    dispatch_sync(socket_queue(), ^{
        if (!active || active.state == WS_CLOSING) return;
        if (active.state == WS_CONNECTING) {
            [active finish:'C' message:@"已断开连接"];
        } else {
            active.state = WS_CLOSING;
            [active armTimeout:1000];
            [active.task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
        }
    });
}

void ct_ws_shutdown(void) {
    dispatch_sync(socket_queue(), ^{
        stopped = YES;
        [active finish:'C' message:@""];
        [events removeAllObjects];
        eventBytes = 0;
    });
}
