/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "myx_package.h"
#include "sha256.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Self-contained strdup (avoids depending on feature-test macros for strdup). */
static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

#define MYX_PKG_MAGIC0 'M'
#define MYX_PKG_MAGIC1 'Y'
#define MYX_PKG_MAGIC2 'X'
#define MYX_PKG_MAGIC3 'M'

/* Runtime API level this parser build supports (see docs/myxm-format.md).
 * 1 = V0.1 runtimes (Android today). 2 = runtimes that load bundled schema-2
 * dependencies; the desktop host is built with 2 (see CMakeLists.txt). Packages
 * with bundled dependencies require min_api >= MYX_PKG_DEPENDENCY_MIN_API, so a
 * runtime below that level refuses them with MYX_PKG_E_API instead of loading
 * the game without its dependencies. */
#ifndef MYX_RUNTIME_API_LEVEL
#define MYX_RUNTIME_API_LEVEL 1
#endif

/* Section types. */
#define SEC_METADATA   1
#define SEC_ICON       2
#define SEC_RESOURCES  3
#define SEC_BINARY     4

#define SEC_ENTRY_SIZE 44u   /* per section table entry */

/* ----------------------------- helpers ----------------------------- */

static bool rd_u16(const uint8_t *d, size_t size, size_t off, uint16_t *v) {
    if (off + 2 > size) return false;
    *v = (uint16_t)(d[off] | ((uint16_t)d[off + 1] << 8));
    return true;
}
static bool rd_u32(const uint8_t *d, size_t size, size_t off, uint32_t *v) {
    if (off + 4 > size) return false;
    *v = (uint32_t)d[off] | ((uint32_t)d[off + 1] << 8) |
         ((uint32_t)d[off + 2] << 16) | ((uint32_t)d[off + 3] << 24);
    return true;
}

/* Minimal strict UTF-8 validator: rejects overlong, surrogates, >0x10FFFF,
 * and truncated sequences. Returns true if [s, s+len) is valid UTF-8. */
static bool utf8_valid(const uint8_t *s, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        int n; uint32_t cp; uint8_t mask;
        if ((c & 0xE0) == 0xC0)      { n = 1; cp = c & 0x1F; mask = 0x80; }
        else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; mask = 0x80; }
        else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; mask = 0x80; }
        else return false; /* continuation or invalid lead byte */
        if (i + (size_t)n + 1 > len) return false;
        for (int k = 1; k <= n; k++) {
            uint8_t cc = s[i + k];
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        /* reject overlong and surrogates and > 0x10FFFF */
        if (cp > 0x10FFFF) return false;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        if (n == 1 && cp < 0x80) return false;
        if (n == 2 && cp < 0x800) return false;
        if (n == 3 && cp < 0x10000) return false;
        (void)mask;
        i += (size_t)n + 1;
    }
    return true;
}

static bool is_empty_str(const char *s) { return !s || (*s == '\0'); }

static const char *REQUIRED_META[] = {
    "id", "name", "version", "author", "description",
    "min_api", "abis", "perms", "entry_abi"
};
#define N_REQUIRED_META (sizeof(REQUIRED_META)/sizeof(REQUIRED_META[0]))

/* ----------------------------- struct ------------------------------ */

struct myx_package {
    const uint8_t *data;
    size_t size;

    char **meta_keys;
    char **meta_vals;
    size_t meta_count;
    size_t meta_cap;

    const uint8_t *icon;
    size_t icon_len;

    struct bin { int abi; char soname[128]; uint16_t entry_abi; const uint8_t *lib; size_t lib_len; } *bins;
    size_t bin_count, bin_cap;

    struct res { char name[128]; myx_res_type type; const uint8_t *data; size_t len; } *res;
    size_t res_count, res_cap;

    /* schema 2 (see docs/myxm-format.md "Schema 2"); schema stays 1 for V0.1 */
    int schema;
    struct dep_decl {
        char name[33];
        char version[32];
        char license[256];
        char soname[128];
    } deps[MYX_PKG_MAX_DEPS];
    size_t dep_count;
};


/* ------------------------ schema 2 helpers ------------------------- */

static bool ch_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static bool lic_idch(char c) { return ch_alnum(c) || c == '.' || c == '+' || c == '-'; }

/* SPDX-style expression grammar (syntax only; license ids are NOT checked
 * against the SPDX list):
 *   expr := term ( ("AND" | "OR") term )*
 *   term := "(" expr ")" | id [ "WITH" id ]
 *   id   := [A-Za-z0-9.+-]+   (not AND / OR / WITH)
 * Tokens are separated by single spaces. */
static bool lic_kw(const char *p, const char *kw, const char **next) {
    size_t n = strlen(kw);
    if (strncmp(p, kw, n) == 0 &&
        (p[n] == '\0' || p[n] == ' ' || p[n] == ')' || p[n] == '(')) {
        *next = p + n; return true;
    }
    return false;
}
static const char *lic_ws(const char *p) { while (*p == ' ') p++; return p; }

static bool lic_is_keyword(const char *p, size_t n) {
    return (n == 2 && memcmp(p, "OR", 2) == 0) ||
           (n == 3 && memcmp(p, "AND", 3) == 0) ||
           (n == 4 && memcmp(p, "WITH", 4) == 0);
}

static bool lic_id(const char **pp) {
    const char *p = lic_ws(*pp);
    size_t n = 0;
    while (lic_idch(p[n])) n++;
    if (n == 0 || lic_is_keyword(p, n)) return false;
    *pp = p + n;
    return true;
}

static bool lic_expr(const char **pp, int depth);

static bool lic_term(const char **pp, int depth) {
    const char *p = lic_ws(*pp);
    if (*p == '(') {
        if (depth >= 8) return false;
        p++;
        if (!lic_expr(&p, depth + 1)) return false;
        p = lic_ws(p);
        if (*p != ')') return false;
        *pp = p + 1;
        return true;
    }
    if (!lic_id(&p)) return false;
    const char *next;
    const char *q = lic_ws(p);
    if (lic_kw(q, "WITH", &next)) {
        q = lic_ws(next);
        if (!lic_id(&q)) return false;
        p = q;
    }
    *pp = p;
    return true;
}

static bool lic_expr(const char **pp, int depth) {
    if (!lic_term(pp, depth)) return false;
    for (;;) {
        const char *p = lic_ws(*pp);
        const char *next;
        if (lic_kw(p, "AND", &next) || lic_kw(p, "OR", &next)) {
            p = lic_ws(next);
            if (!lic_term(&p, depth)) return false;
            *pp = p;
            continue;
        }
        return true;
    }
}

bool myx_license_expr_valid(const char *s) {
    if (!s || strlen(s) == 0 || strlen(s) > 255) return false;
    const char *p = s;
    if (!lic_expr(&p, 0)) return false;
    return *lic_ws(p) == '\0';
}

static bool dep_name_valid(const char *s, size_t n) {
    if (n == 0 || n > 32) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                  (i > 0 && (c == '_' || c == '-'));
        if (!ok) return false;
    }
    return true;
}

static bool version_valid(const char *s) {
    /* 1 to 3 dot-separated decimal components, e.g. 1, 1.2, 1.2.3 */
    int parts = 0;
    const char *p = s;
    if (!*p) return false;
    for (;;) {
        if (!(*p >= '0' && *p <= '9')) return false;
        while (*p >= '0' && *p <= '9') p++;
        parts++;
        if (*p == '\0') break;
        if (*p != '.') return false;
        p++;
    }
    return parts <= 3;
}

/* Bare file name: no path separators, no leading dot, must contain ".so". */
static bool soname_valid(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 127 || s[0] == '.') return false;
    bool has_so = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = ch_alnum(c) || c == '.' || c == '_' || c == '+' || c == '-';
        if (!ok) return false;
    }
    if (strstr(s, ".so") != NULL) has_so = true;
    return has_so;
}

static int abi_from_name(const char *s, size_t n) {
    if (n == 9 && memcmp(s, "arm64-v8a", 9) == 0) return MYX_ABI_ARM64;
    if (n == 6 && memcmp(s, "x86_64", 6) == 0) return MYX_ABI_X86_64;
    if (n == 11 && memcmp(s, "armeabi-v7a", 11) == 0) return MYX_ABI_ARMEABI_V7A;
    return -1;
}

static bool is_reserved_schema2_key(const char *k) {
    return strcmp(k, "license") == 0 || strcmp(k, "license_file") == 0 ||
           strcmp(k, "deps") == 0 || strncmp(k, "dep.", 4) == 0;
}

static const struct res *find_res(const myx_package *pkg, const char *name) {
    for (size_t i = 0; i < pkg->res_count; i++)
        if (strcmp(pkg->res[i].name, name) == 0) return &pkg->res[i];
    return NULL;
}

/* abis must list exactly the ABIs that have a BINARY entry (schema 2 only;
 * V0.1 packages are not checked here to keep them loadable). */
static int check_abis_match_binaries(const myx_package *pkg, const char *abis) {
    bool listed[3] = { false, false, false };
    const char *p = abis;
    for (;;) {
        const char *c = strchr(p, ',');
        size_t n = c ? (size_t)(c - p) : strlen(p);
        int a = abi_from_name(p, n);
        if (a < 0 || listed[a]) return MYX_PKG_E_ABI;   /* unknown or duplicate */
        listed[a] = true;
        if (!c) break;
        p = c + 1;
    }
    for (size_t i = 0; i < pkg->bin_count; i++) {
        int a = pkg->bins[i].abi;
        if (a < 0 || a > 2 || !listed[a]) return MYX_PKG_E_ABI; /* binary not declared */
    }
    for (int a = 0; a < 3; a++) {
        if (!listed[a]) continue;
        bool found = false;
        for (size_t i = 0; i < pkg->bin_count; i++) if (pkg->bins[i].abi == a) found = true;
        if (!found) return MYX_PKG_E_ABI;               /* declared but absent */
    }
    return MYX_PKG_OK;
}

/* Decide the schema and validate all schema-2 declarations. Runs after the
 * BINARY and RESOURCES sections have been parsed. Returns MYX_PKG_OK or the
 * specific error for the first violated rule. */
static int validate_schema(myx_package *pkg) {
    pkg->schema = MYX_PKG_SCHEMA_V1;
    bool any_reserved = false;
    for (size_t i = 0; i < pkg->meta_count; i++)
        if (is_reserved_schema2_key(pkg->meta_keys[i])) any_reserved = true;

    const char *ms = myx_package_meta(pkg, "meta_schema");
    if (!ms) return any_reserved ? MYX_PKG_E_METADATA : MYX_PKG_OK;   /* V0.1 */

    size_t msl = strlen(ms);
    if (msl == 0 || msl > 3) return MYX_PKG_E_METADATA;
    for (const char *p = ms; *p; p++) if (*p < '0' || *p > '9') return MYX_PKG_E_METADATA;
    unsigned long sv = strtoul(ms, NULL, 10);
    if (sv == 0) return MYX_PKG_E_METADATA;
    if (sv > MYX_PKG_SCHEMA_V2) return MYX_PKG_E_VERSION;
    if (sv == MYX_PKG_SCHEMA_V1) return any_reserved ? MYX_PKG_E_METADATA : MYX_PKG_OK;

    /* ---- schema 2 ---- */
    const char *lic = myx_package_meta(pkg, "license");
    if (!lic) return MYX_PKG_E_METADATA;             /* required in schema 2 */
    if (!myx_license_expr_valid(lic)) return MYX_PKG_E_LICENSE;

    const char *lf = myx_package_meta(pkg, "license_file");
    if (lf) {
        /* must name an existing TEXT resource: binary/PNG/other are refused */
        const struct res *lr = find_res(pkg, lf);
        if (!*lf || !lr || lr->type != MYX_RES_TEXT) return MYX_PKG_E_LICENSE;
    }

    const char *deps = myx_package_meta(pkg, "deps");
    if (!deps) return MYX_PKG_E_METADATA;            /* required: "" = none */

    /* declared dependency list */
    size_t n = 0;
    if (*deps) {
        const char *p = deps;
        for (;;) {
            const char *c = strchr(p, ',');
            size_t len = c ? (size_t)(c - p) : strlen(p);
            if (!dep_name_valid(p, len)) return MYX_PKG_E_DEPENDENCY;
            if (n >= MYX_PKG_MAX_DEPS) return MYX_PKG_E_DEPENDENCY;
            for (size_t k = 0; k < n; k++)
                if (strlen(pkg->deps[k].name) == len && memcmp(pkg->deps[k].name, p, len) == 0)
                    return MYX_PKG_E_DEPENDENCY;  /* duplicate */
            memcpy(pkg->deps[n].name, p, len);
            pkg->deps[n].name[len] = '\0';
            n++;
            if (!c) break;
            p = c + 1;
        }
    }
    pkg->dep_count = n;

    /* every dep.* key must belong to a declared dependency and use a known field */
    for (size_t i = 0; i < pkg->meta_count; i++) {
        const char *k = pkg->meta_keys[i];
        if (strncmp(k, "dep.", 4) != 0) continue;
        const char *rest = k + 4;
        const char *dot = strchr(rest, '.');
        if (!dot || dot == rest) return MYX_PKG_E_METADATA;
        size_t nl = (size_t)(dot - rest);
        bool declared = false;
        for (size_t d = 0; d < n; d++)
            if (strlen(pkg->deps[d].name) == nl && memcmp(pkg->deps[d].name, rest, nl) == 0)
                declared = true;
        if (!declared) return MYX_PKG_E_DEPENDENCY;   /* undeclared dependency */
        const char *field = dot + 1;
        if (strcmp(field, "version") != 0 && strcmp(field, "license") != 0 &&
            strcmp(field, "soname") != 0) return MYX_PKG_E_METADATA;
    }

    for (size_t d = 0; d < n; d++) {
        char key[80];
        struct dep_decl *dd = &pkg->deps[d];

        snprintf(key, sizeof key, "dep.%s.version", dd->name);
        const char *ver = myx_package_meta(pkg, key);
        if (!ver || !version_valid(ver) || strlen(ver) >= sizeof dd->version) return MYX_PKG_E_DEPENDENCY;
        snprintf(dd->version, sizeof dd->version, "%s", ver);

        snprintf(key, sizeof key, "dep.%s.soname", dd->name);
        const char *sn = myx_package_meta(pkg, key);
        if (!sn || !soname_valid(sn)) return MYX_PKG_E_DEPENDENCY;
        for (size_t e = 0; e < d; e++)
            if (strcmp(pkg->deps[e].soname, sn) == 0) return MYX_PKG_E_DEPENDENCY; /* clash */
        snprintf(dd->soname, sizeof dd->soname, "%s", sn);

        snprintf(key, sizeof key, "dep.%s.license", dd->name);
        const char *dl = myx_package_meta(pkg, key);
        if (!dl) return MYX_PKG_E_LICENSE;
        if (!myx_license_expr_valid(dl)) return MYX_PKG_E_LICENSE;
        snprintf(dd->license, sizeof dd->license, "%s", dl);

        /* bundled payload must exist as a BINARY-typed resource */
        char rname[64];
        snprintf(rname, sizeof rname, "%s%s", MYX_PKG_DEP_RES_PREFIX, dd->name);
        const struct res *r = find_res(pkg, rname);
        if (!r || r->type != MYX_RES_BINARY) return MYX_PKG_E_DEPENDENCY;
    }

    /* A package that bundles dependencies must declare an API level that
     * understands them. Lower levels refuse it (MYX_PKG_E_API) rather than
     * launching the game without its dependencies. */
    if (n > 0) {
        unsigned long ma = strtoul(myx_package_meta(pkg, "min_api"), NULL, 10);
        if (ma < MYX_PKG_DEPENDENCY_MIN_API) return MYX_PKG_E_DEPENDENCY;
    }

    const char *abis = myx_package_meta(pkg, "abis");
    int ae = check_abis_match_binaries(pkg, abis);
    if (ae != MYX_PKG_OK) return ae;

    pkg->schema = MYX_PKG_SCHEMA_V2;
    return MYX_PKG_OK;
}

/* --------------------------- metadata ----------------------------- */

static int meta_find(const myx_package *pkg, const char *key) {
    for (size_t i = 0; i < pkg->meta_count; i++)
        if (strcmp(pkg->meta_keys[i], key) == 0) return (int)i;
    return -1;
}

static int meta_add(myx_package *pkg, const char *key, const char *val) {
    int idx = meta_find(pkg, key);
    if (idx >= 0) {
        free(pkg->meta_vals[idx]);
        pkg->meta_vals[idx] = xstrdup(val);
        return pkg->meta_vals[idx] ? MYX_PKG_OK : MYX_PKG_E_NOMEM;
    }
    if (pkg->meta_count == pkg->meta_cap) {
        size_t nc = pkg->meta_cap ? pkg->meta_cap * 2 : 8;
        char **nk = realloc(pkg->meta_keys, nc * sizeof(char *));
        if (!nk) return MYX_PKG_E_NOMEM;
        pkg->meta_keys = nk;
        char **nv = realloc(pkg->meta_vals, nc * sizeof(char *));
        if (!nv) return MYX_PKG_E_NOMEM; /* keys array already grown; count not moved */
        pkg->meta_vals = nv; pkg->meta_cap = nc;
    }
    char *kc = xstrdup(key);
    char *vc = xstrdup(val);
    if (!kc || !vc) { free(kc); free(vc); return MYX_PKG_E_NOMEM; }
    pkg->meta_keys[pkg->meta_count] = kc;
    pkg->meta_vals[pkg->meta_count] = vc;
    pkg->meta_count++;
    return MYX_PKG_OK;
}

const char *myx_package_meta(const myx_package *pkg, const char *key) {
    int i = meta_find(pkg, key);
    return i >= 0 ? pkg->meta_vals[i] : NULL;
}
size_t myx_package_meta_count(const myx_package *pkg) { return pkg->meta_count; }
bool myx_package_meta_at(const myx_package *pkg, size_t idx, const char **key, const char **val) {
    if (idx >= pkg->meta_count) return false;
    if (key) *key = pkg->meta_keys[idx];
    if (val) *val = pkg->meta_vals[idx];
    return true;
}

/* --------------------------- accessors ---------------------------- */

bool myx_package_icon(const myx_package *pkg, const uint8_t **png, size_t *png_len) {
    if (!pkg->icon) return false;
    if (png) *png = pkg->icon;
    if (png_len) *png_len = pkg->icon_len;
    return true;
}

bool myx_package_binary(const myx_package *pkg, int abi, const uint8_t **lib, size_t *lib_len,
                        const char **soname, uint16_t *entry_abi) {
    for (size_t i = 0; i < pkg->bin_count; i++) {
        if (pkg->bins[i].abi == abi) {
            if (lib) *lib = pkg->bins[i].lib;
            if (lib_len) *lib_len = pkg->bins[i].lib_len;
            if (soname) *soname = pkg->bins[i].soname;
            if (entry_abi) *entry_abi = pkg->bins[i].entry_abi;
            return true;
        }
    }
    return false;
}

bool myx_package_resource(const myx_package *pkg, const char *name,
                          const uint8_t **data, size_t *len, myx_res_type *type) {
    for (size_t i = 0; i < pkg->res_count; i++) {
        if (strcmp(pkg->res[i].name, name) == 0) {
            if (data) *data = pkg->res[i].data;
            if (len) *len = pkg->res[i].len;
            if (type) *type = pkg->res[i].type;
            return true;
        }
    }
    return false;
}

int myx_package_schema(const myx_package *pkg) {
    return pkg->schema ? pkg->schema : MYX_PKG_SCHEMA_V1;
}
const char *myx_package_license(const myx_package *pkg) {
    return pkg->schema == MYX_PKG_SCHEMA_V2 ? myx_package_meta(pkg, "license") : NULL;
}
const char *myx_package_license_file(const myx_package *pkg) {
    return pkg->schema == MYX_PKG_SCHEMA_V2 ? myx_package_meta(pkg, "license_file") : NULL;
}
size_t myx_package_dep_count(const myx_package *pkg) { return pkg->dep_count; }
bool myx_package_dep(const myx_package *pkg, size_t idx, const char **name,
                     const char **version, const char **license, const char **soname) {
    if (idx >= pkg->dep_count) return false;
    const struct dep_decl *d = &pkg->deps[idx];
    if (name) *name = d->name;
    if (version) *version = d->version;
    if (license) *license = d->license;
    if (soname) *soname = d->soname;
    return true;
}

const char *myx_package_strerror(int code) {
    switch (code) {
        case MYX_PKG_OK:         return "ok";
        case MYX_PKG_E_MAGIC:    return "bad magic bytes";
        case MYX_PKG_E_VERSION:  return "unsupported format version";
        case MYX_PKG_E_TRUNCATED:return "file truncated / too small";
        case MYX_PKG_E_HEADER:   return "inconsistent header";
        case MYX_PKG_E_BOUNDS:   return "section offset/length out of range";
        case MYX_PKG_E_OVERLAP:  return "sections overlap";
        case MYX_PKG_E_HASH:     return "package hash mismatch";
        case MYX_PKG_E_SECHASH:  return "section hash mismatch";
        case MYX_PKG_E_UTF8:     return "invalid UTF-8 in string field";
        case MYX_PKG_E_METADATA: return "missing or malformed metadata";
        case MYX_PKG_E_API:      return "game requires a newer API level than this app supports";
        case MYX_PKG_E_ABI:      return "no compatible binary (ABI) in package";
        case MYX_PKG_E_DUP:      return "duplicate id (resource name or metadata key)";
        case MYX_PKG_E_NOMEM:    return "out of memory";
        case MYX_PKG_E_LICENSE:  return "malformed license declaration";
        case MYX_PKG_E_DEPENDENCY:return "malformed or unresolved dependency declaration";
        default:                 return "generic package error";
    }
}

/* ----------------------------- open ------------------------------- */

static int parse_metadata(myx_package *pkg, const uint8_t *body, size_t len) {
    uint16_t recs;
    if (!rd_u16(body, len, 0, &recs)) return MYX_PKG_E_TRUNCATED;
    size_t off = 2;
    for (uint16_t r = 0; r < recs; r++) {
        uint16_t kl, vl;
        if (!rd_u16(body, len, off, &kl)) return MYX_PKG_E_TRUNCATED;
        off += 2;
        if (off + kl > len) return MYX_PKG_E_TRUNCATED;
        if (!utf8_valid(body + off, kl)) return MYX_PKG_E_UTF8;
        if (memchr(body + off, 0, kl)) return MYX_PKG_E_METADATA; /* would truncate */
        char *key = malloc(kl + 1); if (!key) return MYX_PKG_E_NOMEM;
        memcpy(key, body + off, kl); key[kl] = '\0'; off += kl;
        if (!rd_u16(body, len, off, &vl)) { free(key); return MYX_PKG_E_TRUNCATED; } off += 2;
        if (off + vl > len) { free(key); return MYX_PKG_E_TRUNCATED; }
        if (!utf8_valid(body + off, vl)) { free(key); return MYX_PKG_E_UTF8; }
        if (memchr(body + off, 0, vl)) { free(key); return MYX_PKG_E_METADATA; } /* would truncate */
        char *val = malloc(vl + 1); if (!val) { free(key); return MYX_PKG_E_NOMEM; }
        memcpy(val, body + off, vl); val[vl] = '\0'; off += vl;
        /* Duplicate-key detection must happen BEFORE consuming the key/val. */
        if (meta_find(pkg, key) >= 0) { free(key); free(val); return MYX_PKG_E_DUP; }
        int e = meta_add(pkg, key, val);
        free(key); free(val);
        if (e) return e;
    }
    for (size_t i = 0; i < N_REQUIRED_META; i++)
        if (meta_find(pkg, REQUIRED_META[i]) < 0) return MYX_PKG_E_METADATA;

    /* value sanity: min_api, entry_abi parse to u16; version has dots; abis non-empty */
    const char *min_api = myx_package_meta(pkg, "min_api");
    const char *entry_abi = myx_package_meta(pkg, "entry_abi");
    const char *ver = myx_package_meta(pkg, "version");
    const char *abis = myx_package_meta(pkg, "abis");
    if (is_empty_str(min_api) || is_empty_str(entry_abi) || is_empty_str(ver) ||
        is_empty_str(abis)) return MYX_PKG_E_METADATA;
    /* crude numeric parse checks */
    for (const char *p = min_api; *p; p++) if (*p < '0' || *p > '9') return MYX_PKG_E_METADATA;
    for (const char *p = entry_abi; *p; p++) if (*p < '0' || *p > '9') return MYX_PKG_E_METADATA;
    int dots = 0; for (const char *p = ver; *p; p++) { if (*p == '.') dots++; else if (*p < '0' || *p > '9') return MYX_PKG_E_METADATA; }
    if (dots != 2) return MYX_PKG_E_METADATA;
    if (strlen(abis) == 0) return MYX_PKG_E_METADATA;

    unsigned long ma = strtoul(min_api, NULL, 10);
    unsigned long ea = strtoul(entry_abi, NULL, 10);
    if (ma > MYX_RUNTIME_API_LEVEL) return MYX_PKG_E_API;
    if (ea > MYX_SUPPORTED_ENTRY_ABI) return MYX_PKG_E_VERSION;
    return MYX_PKG_OK;
}

static int parse_binary(myx_package *pkg, const uint8_t *body, size_t len) {
    uint16_t n;
    if (!rd_u16(body, len, 0, &n)) return MYX_PKG_E_TRUNCATED;
    size_t off = 2;
    for (uint16_t i = 0; i < n; i++) {
        if (off + 1 > len) return MYX_PKG_E_TRUNCATED;
        uint8_t abi = body[off]; off += 1;
        uint16_t nl;
        if (!rd_u16(body, len, off, &nl)) return MYX_PKG_E_TRUNCATED;
        off += 2;
        if (off + nl > len) return MYX_PKG_E_TRUNCATED;
        if (!utf8_valid(body + off, nl)) return MYX_PKG_E_UTF8;
        if (pkg->bin_count == pkg->bin_cap) {
            size_t nc = pkg->bin_cap ? pkg->bin_cap * 2 : 4;
            struct bin *nb = realloc(pkg->bins, nc * sizeof(*nb));
            if (!nb) return MYX_PKG_E_NOMEM;
            pkg->bins = nb; pkg->bin_cap = nc;
        }
        struct bin *b = &pkg->bins[pkg->bin_count];
        b->abi = abi;
        memcpy(b->soname, body + off, nl > 127 ? 127 : nl);
        b->soname[nl > 127 ? 127 : nl] = '\0';
        off += nl;
        uint16_t ea;
        if (!rd_u16(body, len, off, &ea)) return MYX_PKG_E_TRUNCATED;
        off += 2;
        if (ea > MYX_SUPPORTED_ENTRY_ABI) return MYX_PKG_E_VERSION; /* format rule 10 */
        b->entry_abi = ea;
        uint32_t doff, dlen;
        if (!rd_u32(body, len, off, &doff)) return MYX_PKG_E_TRUNCATED;
        off += 4;
        if (!rd_u32(body, len, off, &dlen)) return MYX_PKG_E_TRUNCATED;
        off += 4;
        /* data_offset is relative to the start of this section payload and the
         * data must stay INSIDE this section (no aliasing other sections). */
        if ((uint64_t)doff + dlen > (uint64_t)len) return MYX_PKG_E_BOUNDS;
        b->lib = body + doff;
        b->lib_len = dlen;
        pkg->bin_count++;
    }
    return MYX_PKG_OK;
}

static int parse_resources(myx_package *pkg, const uint8_t *body, size_t len) {
    uint16_t n;
    if (!rd_u16(body, len, 0, &n)) return MYX_PKG_E_TRUNCATED;
    size_t off = 2;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t nl;
        if (!rd_u16(body, len, off, &nl)) return MYX_PKG_E_TRUNCATED;
        off += 2;
        if (off + nl > len) return MYX_PKG_E_TRUNCATED;
        if (!utf8_valid(body + off, nl)) return MYX_PKG_E_UTF8;
        if (pkg->res_count == pkg->res_cap) {
            size_t nc = pkg->res_cap ? pkg->res_cap * 2 : 8;
            struct res *nr = realloc(pkg->res, nc * sizeof(*nr));
            if (!nr) return MYX_PKG_E_NOMEM;
            pkg->res = nr; pkg->res_cap = nc;
        }
        struct res *r = &pkg->res[pkg->res_count];
        memcpy(r->name, body + off, nl > 127 ? 127 : nl);
        r->name[nl > 127 ? 127 : nl] = '\0';
        off += nl;
        if (off + 1 > len) return MYX_PKG_E_TRUNCATED;
        r->type = (myx_res_type)body[off]; off += 1;
        if (off + 1 > len) return MYX_PKG_E_TRUNCATED;
        uint8_t comp = body[off]; off += 1;
        if (comp != 0) return MYX_PKG_E_GENERIC; /* only uncompressed in V0.1 */
        uint32_t doff, dlen;
        if (!rd_u32(body, len, off, &doff)) return MYX_PKG_E_TRUNCATED;
        off += 4;
        if (!rd_u32(body, len, off, &dlen)) return MYX_PKG_E_TRUNCATED;
        off += 4;
        /* data_offset relative to section body start; must stay in-section. */
        if ((uint64_t)doff + dlen > (uint64_t)len) return MYX_PKG_E_BOUNDS;
        r->data = body + doff;
        r->len = dlen;
        pkg->res_count++;
        /* duplicate name check */
        for (size_t k = 0; k + 1 < pkg->res_count; k++)
            if (strcmp(pkg->res[k].name, r->name) == 0) return MYX_PKG_E_DUP;
    }
    return MYX_PKG_OK;
}

int myx_package_open(const uint8_t *data, size_t size, int host_abi,
                     myx_package **out, int *out_error_code) {
    *out = NULL;
    if (out_error_code) *out_error_code = MYX_PKG_OK;

    if (size < MYX_PKG_HEADER_SIZE) { if (out_error_code) *out_error_code = MYX_PKG_E_TRUNCATED;
 return MYX_PKG_E_TRUNCATED; }
    if (data[0] != MYX_PKG_MAGIC0 || data[1] != MYX_PKG_MAGIC1 ||
        data[2] != MYX_PKG_MAGIC2 || data[3] != MYX_PKG_MAGIC3) {
        if (out_error_code) *out_error_code = MYX_PKG_E_MAGIC;
        return MYX_PKG_E_MAGIC;
    }
    uint16_t fmt, hsize, scount;
    if (!rd_u16(data, size, 4, &fmt)) { if(out_error_code)*out_error_code=MYX_PKG_E_TRUNCATED; return MYX_PKG_E_TRUNCATED; }
    if (!rd_u16(data, size, 6, &hsize)) { if(out_error_code)*out_error_code=MYX_PKG_E_TRUNCATED; return MYX_PKG_E_TRUNCATED; }
    if (!rd_u16(data, size, 10, &scount)) { if(out_error_code)*out_error_code=MYX_PKG_E_TRUNCATED; return MYX_PKG_E_TRUNCATED; }
    if (fmt > MYX_SUPPORTED_MAX_FORMAT) { if(out_error_code)*out_error_code=MYX_PKG_E_VERSION; return MYX_PKG_E_VERSION; }
    if (hsize < MYX_PKG_HEADER_SIZE || hsize > size) { if(out_error_code)*out_error_code=MYX_PKG_E_HEADER; return MYX_PKG_E_HEADER; }
    uint64_t table_end = (uint64_t)MYX_PKG_HEADER_SIZE + (uint64_t)scount * SEC_ENTRY_SIZE;
    if (table_end > hsize) { if(out_error_code)*out_error_code=MYX_PKG_E_HEADER; return MYX_PKG_E_HEADER; }

    myx_package *pkg = calloc(1, sizeof(*pkg));
    if (!pkg) { if(out_error_code)*out_error_code=MYX_PKG_E_NOMEM; return MYX_PKG_E_NOMEM; }
    pkg->data = data; pkg->size = size;

    /* Section table. */
    typedef struct { uint16_t type; uint32_t offset; uint32_t length; const uint8_t *hash; } sec_t;
    sec_t *secs = NULL;
    if (scount) { secs = calloc(scount, sizeof(sec_t)); if (!secs) { myx_package_close(pkg); if(out_error_code)*out_error_code=MYX_PKG_E_NOMEM; return MYX_PKG_E_NOMEM; } }
    for (uint16_t i = 0; i < scount; i++) {
        size_t e = (size_t)MYX_PKG_HEADER_SIZE + (size_t)i * SEC_ENTRY_SIZE;
        uint16_t ty; uint32_t off, ln;
        if (!rd_u16(data, size, e + 0, &ty)) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_TRUNCATED;
   return MYX_PKG_E_TRUNCATED; }
        if (!rd_u32(data, size, e + 2, &off)) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_TRUNCATED;
   return MYX_PKG_E_TRUNCATED; }
        if (!rd_u32(data, size, e + 6, &ln)) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_TRUNCATED;
   return MYX_PKG_E_TRUNCATED; }
        if (off < hsize) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_BOUNDS;
   return MYX_PKG_E_BOUNDS; }
        if (ln > MYX_MAX_SECTION) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_BOUNDS;
   return MYX_PKG_E_BOUNDS; }
        uint64_t end = (uint64_t)off + (uint64_t)ln;
        if (end > size) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_BOUNDS;
   return MYX_PKG_E_BOUNDS; }
        uint8_t dh[MYX_SHA256_DIGEST_SIZE];
        myx_sha256(data + off, ln, dh);
        if (memcmp(dh, data + e + 10, MYX_SHA256_DIGEST_SIZE) != 0) {
            free(secs); myx_package_close(pkg);
            if (out_error_code) *out_error_code = MYX_PKG_E_SECHASH;
            return MYX_PKG_E_SECHASH;
        }
        secs[i].type = ty; secs[i].offset = off; secs[i].length = ln; secs[i].hash = data + e + 10;
    }
    /* overlap check (sort by offset) */
    for (uint16_t i = 0; i + 1 < scount; i++)
        for (uint16_t j = i + 1; j < scount; j++)
            if (secs[j].offset < secs[i].offset) { sec_t t = secs[i]; secs[i] = secs[j]; secs[j] = t; }
    for (uint16_t i = 0; i + 1 < scount; i++) {
        uint64_t a_end = (uint64_t)secs[i].offset + secs[i].length;
        if (a_end > (uint64_t)secs[i+1].offset) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_OVERLAP;
   return MYX_PKG_E_OVERLAP; }
    }

    /* locate required/optional sections */
    const uint8_t *meta_body = NULL; size_t meta_len = 0;
    const uint8_t *bin_body = NULL;  size_t bin_len = 0;
    const uint8_t *res_body = NULL;  size_t res_len = 0;
    int have_meta = 0, have_bin = 0, have_res = 0;
    for (uint16_t i = 0; i < scount; i++) {
        const uint8_t *b = data + secs[i].offset; size_t l = secs[i].length;
        switch (secs[i].type) {
            case SEC_METADATA:  if (!have_meta) { meta_body = b; meta_len = l; have_meta = 1; } break;
            case SEC_BINARY:    if (!have_bin)  { bin_body = b;  bin_len = l;  have_bin = 1; }  break;
            case SEC_RESOURCES: if (!have_res)  { res_body = b;  res_len = l;  have_res = 1; }  break;
            case SEC_ICON:      if (!pkg->icon) { pkg->icon = b; pkg->icon_len = l; } break;
            default: break; /* unknown sections skippable */
        }
    }
    if (!have_meta) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_METADATA;
   return MYX_PKG_E_METADATA; }
    if (!have_bin)  { free(secs); myx_package_close(pkg);
    if (out_error_code) *out_error_code = MYX_PKG_E_ABI;
    return MYX_PKG_E_ABI; }

    int e = parse_metadata(pkg, meta_body, meta_len);
    if (e) { free(secs); myx_package_close(pkg); if(out_error_code)*out_error_code=e; return e; }
    e = parse_binary(pkg, bin_body, bin_len);
    if (e) { free(secs); myx_package_close(pkg); if(out_error_code)*out_error_code=e; return e; }
    if (have_res) {
        e = parse_resources(pkg, res_body, res_len);
        if (e) { free(secs); myx_package_close(pkg); if(out_error_code)*out_error_code=e; return e; }
    }
    e = validate_schema(pkg);
    if (e) { free(secs); myx_package_close(pkg); if (out_error_code) *out_error_code = e; return e; }
    /* ABI presence for the host */
    if (host_abi >= 0) {
        bool ok = false;
        for (size_t i = 0; i < pkg->bin_count; i++) if (pkg->bins[i].abi == host_abi) ok = true;
        if (!ok) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_ABI;
   return MYX_PKG_E_ABI; }
    }

    /* whole-package hash (zero the stored field, hash entire file) */
    uint8_t *copy = malloc(size);
    if (!copy) { free(secs); myx_package_close(pkg);
   if (out_error_code) *out_error_code = MYX_PKG_E_NOMEM;
   return MYX_PKG_E_NOMEM; }
    memcpy(copy, data, size);
    memset(copy + 12, 0, MYX_SHA256_DIGEST_SIZE);
    uint8_t ph[MYX_SHA256_DIGEST_SIZE];
    myx_sha256(copy, size, ph);
    free(copy);
    if (memcmp(ph, data + 12, MYX_SHA256_DIGEST_SIZE) != 0) {
        free(secs); myx_package_close(pkg);
        if (out_error_code) *out_error_code = MYX_PKG_E_HASH;
        return MYX_PKG_E_HASH;
    }

    free(secs);
    *out = pkg;
    return MYX_PKG_OK;
}

void myx_package_close(myx_package *pkg) {
    if (!pkg) return;
    for (size_t i = 0; i < pkg->meta_count; i++) { free(pkg->meta_keys[i]); free(pkg->meta_vals[i]); }
    free(pkg->meta_keys); free(pkg->meta_vals);
    free(pkg->bins); free(pkg->res);
    free(pkg);
}

int myx_package_extract_binary(const myx_package *pkg, int abi, const char *path) {
    const uint8_t *lib; size_t len; const char *soname; uint16_t ea;
    if (!myx_package_binary(pkg, abi, &lib, &len, &soname, &ea)) return MYX_PKG_E_ABI;
    FILE *f = fopen(path, "wb");
    if (!f) return MYX_PKG_E_GENERIC;
    if (fwrite(lib, 1, len, f) != len) { fclose(f); return MYX_PKG_E_GENERIC; }
    if (fclose(f) != 0) return MYX_PKG_E_GENERIC;
    return MYX_PKG_OK;
}
