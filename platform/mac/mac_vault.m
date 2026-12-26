#import "mac_common.h"
#import <Security/Security.h>

enum { Create = 1, Unlock, Secret, ChooseFile, ChooseFolder, CreateFile };
enum { ReadCredential = 1, WriteCredential, ForgetCredential };

uint64_t ct_vault_input(uint32_t kind, uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        if (kind == ChooseFile || kind == ChooseFolder || kind == CreateFile) {
            NSSavePanel *panel;
            if (kind == CreateFile) {
                panel = NSSavePanel.savePanel;
                panel.nameFieldStringValue = @"secrets.kdbx";
                panel.prompt = @"选择位置";
            } else {
                NSOpenPanel *open = NSOpenPanel.openPanel;
                open.canChooseDirectories = kind == ChooseFolder;
                open.canChooseFiles = kind == ChooseFile;
                open.showsHiddenFiles = YES;
                open.allowsMultipleSelection = NO;
                panel = open;
            }
            if ([panel runModal] != NSModalResponseOK) return 0;
            return ct_copy([panel.URL.path dataUsingEncoding:NSUTF8StringEncoding], out, cap);
        }
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = kind == Create ? @"设置密钥库主密码" :
                            kind == Unlock ? @"解锁密钥库" : @"输入新的密钥值";
        alert.informativeText = kind == Create ? @"至少 10 个字符。请另行保管主密码，遗忘后无法恢复。" :
            kind == Unlock ? @"在本机解锁 KDBX，不会将主密码提供给 Agent。" : @"使用原生安全输入框，本次输入不会保存到草稿。";
        NSSecureTextField *field = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 0, 336, 26)];
        field.placeholderString = kind == Secret ? @"密钥值" : @"主密码";
        NSSecureTextField *again = nil;
        NSView *view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 336, kind == Create ? 62 : 26)];
        [view addSubview:field];
        if (kind == Create) {
            [field setFrameOrigin:NSMakePoint(0, 36)];
            again = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 0, 336, 26)];
            again.placeholderString = @"再次输入主密码";
            [view addSubview:again];
            field.nextKeyView = again;
        }
        alert.accessoryView = view;
        alert.window.initialFirstResponder = field;
        [alert addButtonWithTitle:kind == Create ? @"创建" : kind == Unlock ? @"解锁" : @"保存"];
        [alert addButtonWithTitle:@"取消"];
        if ([alert runModal] != NSAlertFirstButtonReturn) return 0;
        if (again && ![again.stringValue isEqual:field.stringValue]) return cap + 1;
        return ct_copy([field.stringValue dataUsingEncoding:NSUTF8StringEncoding], out, cap);
    }
}

// Only used if the owner opted into "remember on this device". The HTTP
// document key has a distinct service name and is never used here.
uint64_t ct_vault_credential(uint32_t mode, const uint8_t *account, uint64_t n,
                             const uint8_t *value, uint64_t size, uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        NSString *name = ct_string(account, n);
        if (!name.length) return 0;
        NSDictionary *q = @{(__bridge id)kSecClass:(__bridge id)kSecClassGenericPassword,
                            (__bridge id)kSecAttrAccount:name,
                            (__bridge id)kSecAttrService:@"com.flygethu.cliptools.vault.unlock.v1"};
        NSMutableDictionary *a = [q mutableCopy];
        if (mode == ForgetCredential) {
            OSStatus rc = SecItemDelete((__bridge CFDictionaryRef)q);
            return rc == errSecSuccess || rc == errSecItemNotFound;
        }
        if (mode == WriteCredential && size && size <= 4096) {
            NSDictionary *change = @{(__bridge id)kSecValueData:[NSData dataWithBytes:value length:size]};
            [a addEntriesFromDictionary:change];
            OSStatus rc = SecItemAdd((__bridge CFDictionaryRef)a, NULL);
            if (rc == errSecDuplicateItem)
                rc = SecItemUpdate((__bridge CFDictionaryRef)q, (__bridge CFDictionaryRef)change);
            return rc == errSecSuccess;
        }
        if (mode != ReadCredential) return 0;
        a[(__bridge id)kSecReturnData] = @YES;
        CFTypeRef result = NULL;
        if (SecItemCopyMatching((__bridge CFDictionaryRef)a, &result)) return 0;
        return ct_copy(CFBridgingRelease(result), out, cap);
    }
}
