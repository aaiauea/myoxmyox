/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_package.h - .myxm package open/validate (read side) + builder (write side).
 *
 * Format spec: docs/myxm-format.md. All numeric fields little-endian, fixed
 * widths. Never trust a length read from the file: every offset/length is
 * bounds-checked with overflow-safe 64-bit arithmetic.
 */
#ifndef MYX_PACKAGE_H
#define MYX_PACKAGE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ABI identifiers (match docs/myxm-format.md). */
#define MYX_ABI_ARM64       0
#define MYX_ABI_X86_64      1
#define MYX_ABI_ARMEABI_V7A 2

#define MYX_SUPPORTED_MAX_FORMAT 1
#define MYX_SUPPORTED_ENTRY_ABI  1
/* Host ABI for the desktop build (x86_64). Android passes MYX_ABI_ARM64. */
#ifndef MYX_HOST_ABI
#define MYX_HOST_ABI MYX_ABI_X86_64
#endif

#define MYX_MAX_SECTION (256u * 1024u * 1024u)  /* 256 MiB per section */
#define MYX_PKG_HEADER_SIZE 64u

/* Error codes (also used as validation report severities). */
typedef enum {
    MYX_PKG_OK          = 0,
    MYX_PKG_E_MAGIC     = 1,   /* bad magic */
    MYX_PKG_E_VERSION   = 2,   /* unsupported format version */
    MYX_PKG_E_TRUNCATED = 3,   /* file too small for header/section */
    MYX_PKG_E_HEADER    = 4,   /* inconsistent header fields */
    MYX_PKG_E_BOUNDS    = 5,   /* section offset/length out of range / overflow */
    MYX_PKG_E_OVERLAP   = 6,   /* sections overlap */
    MYX_PKG_E_HASH      = 7,   /* whole-package hash mismatch */
    MYX_PKG_E_SECHASH   = 8,   /* a section hash mismatch */
    MYX_PKG_E_UTF8      = 9,   /* invalid UTF-8 in a string field */
    MYX_PKG_E_METADATA  = 10,  /* missing/required metadata or malformed value */
    MYX_PKG_E_API       = 11,  /* min_api > runtime supported API level */
    MYX_PKG_E_ABI       = 12,  /* no binary for a supported ABI */
    MYX_PKG_E_DUP       = 13,  /* duplicate id (resource name / metadata key) */
    MYX_PKG_E_NOMEM     = 14,  /* allocation failure */
    MYX_PKG_E_GENERIC   = 15,
    MYX_PKG_E_LICENSE   = 16,  /* malformed license expression / license_file */
    MYX_PKG_E_DEPENDENCY= 17   /* malformed or unresolved dependency declaration */
} myx_pkg_error;

typedef enum {
    MYX_RES_OTHER  = 0,
    MYX_RES_PNG    = 1,
    MYX_RES_TEXT   = 2,
    MYX_RES_BINARY = 3
} myx_res_type;

typedef struct myx_package myx_package;

/*
 * Open + fully validate a package. `data`/`size` is the whole file buffer and
 * must stay alive for the lifetime of the returned package (we borrow it).
 * `host_abi` is the ABI the runtime can load (MYX_ABI_*); pass -1 to skip the
 * ABI check. On success returns MYX_PKG_OK and sets *out. On failure returns the
 * error code and sets *out to NULL (and *out_error_code if not NULL).
 */
int myx_package_open(const uint8_t *data, size_t size, int host_abi,
                     myx_package **out, int *out_error_code);

void myx_package_close(myx_package *pkg);

/* Metadata. Returns NULL if the key is absent. */
const char *myx_package_meta(const myx_package *pkg, const char *key);
size_t      myx_package_meta_count(const myx_package *pkg);
bool        myx_package_meta_at(const myx_package *pkg, size_t idx,
                               const char **key, const char **val);

/* Icon (PNG). Valid only if myx_package_icon returns true. Borrowed pointers. */
bool myx_package_icon(const myx_package *pkg, const uint8_t **png, size_t *png_len);

/* Native library for an ABI. Borrowed pointers. */
bool myx_package_binary(const myx_package *pkg, int abi,
                        const uint8_t **lib, size_t *lib_len,
                        const char **soname, uint16_t *entry_abi);

/* Resource lookup by name. Borrowed pointers. */
bool myx_package_resource(const myx_package *pkg, const char *name,
                          const uint8_t **data, size_t *len, myx_res_type *type);

/* ---- schema 2: license and dependency declarations (see docs/myxm-format.md)
 * myx_package_schema() returns 1 for V0.1 packages (no declarations) and 2 for
 * packages that declare `meta_schema = 2`. Accessors return NULL / 0 for V0.1. */
#define MYX_PKG_SCHEMA_V1 1
#define MYX_PKG_SCHEMA_V2 2
#define MYX_PKG_MAX_DEPS  32
/* Bundled dependency payloads are RESOURCES entries named MYX_PKG_DEP_RES_PREFIX + name. */
#define MYX_PKG_DEP_RES_PREFIX "dep/"
/* First min_api value whose runtimes load bundled dependencies. Packages with
 * one or more dependencies must declare min_api >= this value. Values 0 and 1
 * keep their V0.1 meaning. */
#define MYX_PKG_DEPENDENCY_MIN_API 2

int         myx_package_schema(const myx_package *pkg);
const char *myx_package_license(const myx_package *pkg);      /* SPDX-style expression */
const char *myx_package_license_file(const myx_package *pkg); /* resource name or NULL */
size_t      myx_package_dep_count(const myx_package *pkg);
bool        myx_package_dep(const myx_package *pkg, size_t idx, const char **name,
                            const char **version, const char **license, const char **soname);

/* SPDX-style license expression syntax check (syntax only, not SPDX list). */
bool myx_license_expr_valid(const char *s);

/* Extract the binary for `abi` to a file at `path`. Returns MYX_PKG_OK or error. */
int myx_package_extract_binary(const myx_package *pkg, int abi, const char *path);

const char *myx_package_strerror(int code);

/* ---------------------------------------------------------------- builder */
typedef struct myx_pkg_builder myx_pkg_builder;

myx_pkg_builder *myx_pkg_builder_create(void);
void             myx_pkg_builder_destroy(myx_pkg_builder *b);

int myx_pkg_builder_set_meta(myx_pkg_builder *b, const char *key, const char *val); /* overwrites */
int myx_pkg_builder_set_icon(myx_pkg_builder *b, const uint8_t *png, size_t len);
int myx_pkg_builder_add_resource(myx_pkg_builder *b, const char *name,
                                 myx_res_type type, const uint8_t *data, size_t len);
int myx_pkg_builder_add_binary(myx_pkg_builder *b, int abi, const char *soname,
                               uint16_t entry_abi, const uint8_t *lib, size_t len);

/*
 * Serialize to *out. If *out is NULL, malloc() is used (caller frees with free()).
 * Returns MYX_PKG_OK or an error code.
 */
int myx_pkg_builder_serialize(myx_pkg_builder *b, uint8_t **out, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* MYX_PACKAGE_H */
