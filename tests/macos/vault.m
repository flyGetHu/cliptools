// Only a unique temporary test account is used. Never query the everyday vault.
#import "../../platform/mac/mac_vault.m"
#include <assert.h>

int main(void) {
    @autoreleasepool {
        NSData *account = [NSUUID.UUID.UUIDString dataUsingEncoding:NSUTF8StringEncoding];
        NSData *value = [NSUUID.UUID.UUIDString dataUsingEncoding:NSUTF8StringEncoding];
        uint8_t buffer[128] = {0};
        uint64_t n = ct_vault_credential(ReadCredential, account.bytes, account.length,
                                         NULL, 0, buffer, sizeof buffer);
        assert(!n);
        assert(ct_vault_credential(WriteCredential, account.bytes, account.length,
                                   value.bytes, value.length, NULL, 0));
        n = ct_vault_credential(ReadCredential, account.bytes, account.length,
                                NULL, 0, buffer, sizeof buffer);
        BOOL equal = n == value.length && !memcmp(value.bytes, buffer, n);
        assert(ct_vault_credential(ForgetCredential, account.bytes, account.length,
                                   NULL, 0, NULL, 0));
        assert(equal && !ct_vault_credential(ReadCredential, account.bytes, account.length,
                                            NULL, 0, buffer, sizeof buffer));
        puts("Optional vault Keychain remember, read and forget passed");
    }
    return 0;
}
