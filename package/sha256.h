/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * sha256.h - minimal, dependency-free SHA-256 (FIPS 180-4).
 *
 * Self-contained implementation (public-domain style algorithm). Used for
 * per-section and whole-package integrity in the .myxm format. No external
 * crypto dependency (keeps the host build network-free).
 */
#ifndef MYX_SHA256_H
#define MYX_SHA256_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MYX_SHA256_DIGEST_SIZE 32

typedef struct {
    uint32_t state[8];
    uint64_t count;        /* total bit count */
    uint8_t  buffer[64];
    size_t   buflen;
} myx_sha256_ctx;

void myx_sha256_init(myx_sha256_ctx *ctx);
void myx_sha256_update(myx_sha256_ctx *ctx, const void *data, size_t len);
/* Writes MYX_SHA256_DIGEST_SIZE bytes to out. */
void myx_sha256_final(myx_sha256_ctx *ctx, uint8_t out[MYX_SHA256_DIGEST_SIZE]);

/* One-shot helper. */
void myx_sha256(const void *data, size_t len, uint8_t out[MYX_SHA256_DIGEST_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* MYX_SHA256_H */
