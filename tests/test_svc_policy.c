#include <stdio.h>
#include <string.h>
#include "sha256.h"
#include "svc_policy.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
} while(0)

static bool hash_is(const void *d, size_t n, const char *hex)
{
    Sha256 s; uint8_t out[32];
    sha256_init(&s); sha256_update(&s, d, n); sha256_final(&s, out);
    return sha256_matches_hex(out, hex);
}

static int test_sha256(void)
{
    int fails = 0;
    printf("  test_sha256...\n");
    ASSERT(hash_is("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "empty");
    ASSERT(hash_is("abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "abc");
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    ASSERT(hash_is(m, strlen(m), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "two-block message");
    ASSERT(hash_is(m, strlen(m), "248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1"), "hex compare is case-insensitive");

    /* streaming in odd chunks equals one-shot */
    static char big[1000];
    for (int i = 0; i < 1000; i++) big[i] = (char)(i * 7);
    Sha256 a, b; uint8_t da[32], db[32];
    sha256_init(&a); sha256_update(&a, big, 1000); sha256_final(&a, da);
    sha256_init(&b);
    for (int off = 0, step = 1; off < 1000; step = step * 3 % 97 + 1) {
        int n = step < 1000 - off ? step : 1000 - off;
        sha256_update(&b, big + off, (size_t)n); off += n;
    }
    sha256_final(&b, db);
    ASSERT(memcmp(da, db, 32) == 0, "chunked == one-shot");
    ASSERT(!sha256_matches_hex(da, "abc"), "short hex rejected");
    ASSERT(!sha256_matches_hex(da, NULL), "null hex rejected");
    char bad[65];
    memset(bad, 'z', 64); bad[64] = 0;
    ASSERT(!sha256_matches_hex(da, bad), "non-hex rejected");
    return fails;
}

static int test_policy(void)
{
    int fails = 0;
    printf("  test_policy...\n");
    ASSERT(svc_group_attrs_active(0x7), "enabled (mandatory|default|enabled)");
    ASSERT(!svc_group_attrs_active(0x10), "deny-only group is not held");
    ASSERT(!svc_group_attrs_active(0x14), "enabled + deny-only (UAC filtered) is not held");
    ASSERT(!svc_group_attrs_active(0x3), "disabled group is not held");

    ASSERT(svc_token_may_create_journal(true, 0x7, 2, true), "elevated full-token admin");
    ASSERT(svc_token_may_create_journal(true, 0x7, 1, true), "admin with no split token (UAC off)");
    ASSERT(!svc_token_may_create_journal(true, 0x14, 3, false), "UAC-filtered admin refused");
    ASSERT(!svc_token_may_create_journal(true, 0x7, 3, false), "limited token refused");
    ASSERT(!svc_token_may_create_journal(true, 0x7, 2, false), "not elevated refused");
    ASSERT(!svc_token_may_create_journal(true, 0x7, 3, true), "limited type refused even if flagged elevated");
    ASSERT(!svc_token_may_create_journal(false, 0x7, 2, true), "no Administrators SID");
    ASSERT(!svc_token_may_create_journal(true, 0x3, 2, true), "Administrators disabled");

    ASSERT(svc_acl_mask_is_write(0x2) && svc_acl_mask_is_write(0x4), "add file / subdirectory");
    ASSERT(svc_acl_mask_is_write(0x10000) && svc_acl_mask_is_write(0x40000) && svc_acl_mask_is_write(0x80000), "delete / dac / owner");
    ASSERT(svc_acl_mask_is_write(0x10000000) && svc_acl_mask_is_write(0x40000000), "generic all / write");
    ASSERT(!svc_acl_mask_is_write(0x001200A9), "read/execute is not write");
    return fails;
}

int test_svc_policy_run(void)
{
    int fails = 0;
    printf("[svc_policy]\n");
    fails += test_sha256();
    fails += test_policy();
    printf("[svc_policy] %d failures\n\n", fails);
    return fails;
}
