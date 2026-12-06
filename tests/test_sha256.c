/* SPDX-License-Identifier: GPL-3.0-only */
/* test_sha256.c - FIPS 180-4 test vectors + incremental-update equivalence. */
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void hex(const uint8_t d[32], char out[65]) {
    for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", d[i]);
    out[64] = '\0';
}

static void check(const char *name, const uint8_t got[32], const char *want) {
    char h[65];
    hex(got, h);
    if (strcmp(h, want) != 0) {
        printf("FAIL %s: got %s want %s\n", name, h, want);
        failures++;
    } else {
        printf("ok   %s\n", name);
    }
}

int main(void) {
    uint8_t d[32];

    /* FIPS 180-4 / NIST vectors */
    myx_sha256("", 0, d);
    check("empty", d, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    myx_sha256("abc", 3, d);
    check("abc", d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    myx_sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    check("448-bit", d, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    /* one million 'a' (exercises multi-block + 64-bit length) */
    {
        uint8_t *buf = malloc(1000000);
        memset(buf, 'a', 1000000);
        myx_sha256(buf, 1000000, d);
        check("1M x 'a'", d, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
        free(buf);
    }

    /* padding boundary cases: lengths 55..65 around the 56/64 block edges.
     * Expected values are SHA-256 of N 'z' bytes (verified against an
     * independent implementation). */
    {
        struct { size_t n; const char *want; } v[] = {
            {55, "5a383411d906da80612f366cb9b90ae54bcf6e7743b4117ace0884d98cd159ca"},
            {56, "c66a5b692b9a20229733ef8b87cfec52679c86a0c0245643484c46d4dcd82afa"},
            {63, "85021e4907c21645631d596eee989bf43c2cd56b074175d5393804dbf1744412"},
            {64, "72996563049cc84daa2c3f31fd5c3d10770e69d6ebbb8da5b6d76db303dbae43"},
            {65, "57685f5e43ddac1567f4d404c357c44bab70744b8b6af6009760389170c5c062"},
        };
        for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
            char name[32];
            uint8_t buf[65];
            memset(buf, 'z', v[i].n);
            sprintf(name, "%zu x 'z'", v[i].n);
            myx_sha256(buf, v[i].n, d);
            check(name, d, v[i].want);
        }
    }

    /* incremental updates must equal one-shot */
    {
        myx_sha256_ctx ctx;
        myx_sha256_init(&ctx);
        for (int i = 0; i < 1000; i++) myx_sha256_update(&ctx, "abcdefgh", 8);
        myx_sha256_final(&ctx, d);
        uint8_t *buf = malloc(8000);
        for (int i = 0; i < 1000; i++) memcpy(buf + i * 8, "abcdefgh", 8);
        uint8_t d2[32];
        myx_sha256(buf, 8000, d2);
        free(buf);
        char h1[65], h2[65];
        hex(d, h1); hex(d2, h2);
        if (strcmp(h1, h2) != 0) {
            printf("FAIL incremental: %s != %s\n", h1, h2);
            failures++;
        } else {
            printf("ok   incremental (8000 bytes, chunked by 8)\n");
        }
    }

    if (failures) { printf("%d FAILURES\n", failures); return 1; }
    printf("sha256: all tests passed\n");
    return 0;
}
