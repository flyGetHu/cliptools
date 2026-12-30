// Run with the real Unix sockets, temporary data and a headless stand-in for NSWindow.
// clang -std=c23 -fobjc-arc -framework AppKit tests/macos/storage_workspace.m -o "$tmp/test"
#import "../../platform/mac/mac_workspace.m"
#include <assert.h>

static bool closed, minimized;
@interface TestWindow : NSObject
@end
@implementation TestWindow
- (void)performClose:(id)sender { closed = true; }
- (void)miniaturize:(id)sender { minimized = true; }
- (BOOL)isMiniaturized { return minimized; }
- (void)deminiaturize:(id)sender { minimized = false; }
- (void)makeKeyAndOrderFront:(id)sender {}
@end

NSWindow *ct_mac_window(void) {
    static TestWindow *window;
    if (!window) window = [TestWindow new];
    return (NSWindow *)window;
}
void ct_mac_event(const char *name) { fprintf(stderr, "%s\n", name); }
void ct_mac_notice(NSString *text) { fprintf(stderr, "%s\n", text.UTF8String); }

static void run_child(void) {
    const char *path = getenv("CLIPTOOLS_DATA_DIR");
    assert(path && ct_single_instance((const uint8_t *)path, strlen(path), 1));
    assert(role == Workspace);
    assert(!ct_workspace_open(NULL, 0));
    ct_workspace_minimize();
    assert(minimized);
    bool slow = getenv("CT_TEST_SLOW_START") != NULL;
    if (slow) usleep(2700000); // Longer than the launcher's shutdown deadline.
    int received = 0;
    uint64_t deadline = now_ms() + (slow ? 1000 : 15000);
    while (!closed && now_ms() < deadline) {
        ct_instance_activate_poll();
        uint64_t length = ct_workspace_curl(NULL, 0);
        if (length) {
            assert(length == MaxCurl);
            NSMutableData *data = [NSMutableData dataWithLength:length];
            assert(ct_workspace_curl(data.mutableBytes, length) == MaxCurl);
            assert(!ct_workspace_curl(NULL, 0));
            assert(!memcmp(data.bytes, "curl ", 5));
            const uint8_t *bytes = data.bytes;
            for (size_t i = 5; i < MaxCurl; ++i) assert(bytes[i] == (uint8_t)i);
            ++received;
        }
        usleep(5000);
    }
    ct_workspace_close();
    assert(closed);
    if (!slow) assert(!minimized && received == 1);
}

static NSTask *start_task(NSString *flag) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:@(executable)];
    task.arguments = @[flag];
    assert([task launchAndReturnError:nil]);
    return task;
}

static void finish_task(NSTask *task) {
    [task waitUntilExit];
    assert(!task.terminationStatus);
}

static void run_parent(bool immediateQuit) {
    char path[] = "/tmp/cliptools-workspace.XXXXXX";
    assert(mkdtemp(path));
    assert(!chmod(path, 0500));
    assert(!setenv("CLIPTOOLS_DATA_DIR", path, 1));
    assert(ct_single_instance((const uint8_t *)path, strlen(path), 0));
    if (immediateQuit) {
        assert(!setenv("CT_TEST_SLOW_START", "1", 1));
        assert(ct_workspace_open(NULL, 0));
        ct_workspace_close();
        finish_task(launched);
        assert(access(endpoints[Launcher].lockPath, F_OK));
        assert(access(endpoints[Workspace].lockPath, F_OK));
        assert(!rmdir(path));
        return;
    }
    NSTask *repeated = start_task(@"--repeat");
    bool activated = false;
    uint64_t deadline = now_ms() + 2000;
    while (!activated && now_ms() < deadline) {
        activated = ct_instance_activate_poll();
        usleep(5000);
    }
    finish_task(repeated);
    assert(activated);
    NSMutableData *curl = [NSMutableData dataWithLength:MaxCurl];
    uint8_t *bytes = curl.mutableBytes;
    memcpy(bytes, "curl ", 5);
    for (size_t i = 5; i < MaxCurl; ++i) bytes[i] = (uint8_t)i;
    assert(!ct_workspace_open(bytes, MaxCurl + 1));
    assert(ct_workspace_open(bytes, MaxCurl));
    deadline = now_ms() + 10500;
    while (atomic_load(&sending) && now_ms() < deadline) {
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(!atomic_load(&sending));
    assert(owner(Workspace) == launched.processIdentifier);
    finish_task(start_task(@"--foreign"));
    assert(ct_workspace_open(NULL, 0));
    while (atomic_load(&sending) && now_ms() < deadline) usleep(5000);
    usleep(100000);
    ct_workspace_close();
    finish_task(launched);
    for (int i = 0; i < 2; ++i) {
        assert(access(endpoints[i].address.sun_path, F_OK));
        assert(access(endpoints[i].lockPath, F_OK));
    }
    assert(!rmdir(path));
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 2 && !strcmp(argv[1], "--repeat")) {
            const char *path = getenv("CLIPTOOLS_DATA_DIR");
            return ct_single_instance((const uint8_t *)path, strlen(path), 0);
        }
        if (argc == 2 && !strcmp(argv[1], "--foreign")) {
            // Even the same executable and user cannot import/close without
            // owning the specific launcher's role lock.
            assert(init_endpoints(@(getenv("CLIPTOOLS_DATA_DIR"))));
            NSMutableData *payload = [NSMutableData dataWithLength:3];
            assert(!send_message(Workspace, Import, payload, now_ms() + 500));
            assert(!send_message(Workspace, CloseWorkspace, nil, now_ms() + 500));
            return 0;
        }
        if (argc == 2 && !strcmp(argv[1], "--http-window")) run_child();
        else if (argc == 2 && !strcmp(argv[1], "--immediate-quit")) run_parent(true);
        else {
            run_parent(false);
            finish_task(start_task(@"--immediate-quit"));
            puts("Single-instance wake, 4 MiB transfer, peer checks, focus and startup shutdown passed");
        }
    }
    return 0;
}
