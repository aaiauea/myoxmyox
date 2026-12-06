/* SPDX-License-Identifier: GPL-3.0-only */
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

#define SEC_METADATA   1
#define SEC_ICON       2
#define SEC_RESOURCES  3
#define SEC_BINARY     4

struct myx_pkg_builder {
    struct { char *key; char *val; } *meta;
    size_t meta_count, meta_cap;

    uint8_t *icon; size_t icon_len;

    struct { char *name; myx_res_type type; uint8_t *data; size_t len; } *res;
    size_t res_count, res_cap;

    struct { int abi; char soname[128]; uint16_t entry_abi; uint8_t *data; size_t len; } *bins;
    size_t bin_count, bin_cap;
};

myx_pkg_builder *myx_pkg_builder_create(void) {
    return calloc(1, sizeof(myx_pkg_builder));
}

void myx_pkg_builder_destroy(myx_pkg_builder *b) {
    if (!b) return;
    for (size_t i = 0; i < b->meta_count; i++) { free(b->meta[i].key); free(b->meta[i].val); }
    free(b->meta);
    free(b->icon);
    for (size_t i = 0; i < b->res_count; i++) { free(b->res[i].name); free(b->res[i].data); }
    free(b->res);
    for (size_t i = 0; i < b->bin_count; i++) free(b->bins[i].data);
    free(b->bins);
    free(b);
}

int myx_pkg_builder_set_meta(myx_pkg_builder *b, const char *key, const char *val) {
    for (size_t i = 0; i < b->meta_count; i++) {
        if (strcmp(b->meta[i].key, key) == 0) {
            free(b->meta[i].val); b->meta[i].val = xstrdup(val);
            return b->meta[i].val ? MYX_PKG_OK : MYX_PKG_E_NOMEM;
        }
    }
    if (b->meta_count == b->meta_cap) {
        size_t nc = b->meta_cap ? b->meta_cap * 2 : 8;
        void *nm = realloc(b->meta, nc * sizeof(*b->meta)); if (!nm) return MYX_PKG_E_NOMEM;
        b->meta = nm; b->meta_cap = nc;
    }
    b->meta[b->meta_count].key = xstrdup(key);
    b->meta[b->meta_count].val = xstrdup(val);
    if (!b->meta[b->meta_count].key || !b->meta[b->meta_count].val) return MYX_PKG_E_NOMEM;
    b->meta_count++;
    return MYX_PKG_OK;
}

int myx_pkg_builder_set_icon(myx_pkg_builder *b, const uint8_t *png, size_t len) {
    free(b->icon);
    b->icon = malloc(len ? len : 1);
    if (!b->icon) return MYX_PKG_E_NOMEM;
    if (len) memcpy(b->icon, png, len);
    b->icon_len = len;
    return MYX_PKG_OK;
}

int myx_pkg_builder_add_resource(myx_pkg_builder *b, const char *name, myx_res_type type,
                                 const uint8_t *data, size_t len) {
    for (size_t i = 0; i < b->res_count; i++)
        if (strcmp(b->res[i].name, name) == 0) return MYX_PKG_E_DUP;
    if (b->res_count == b->res_cap) {
        size_t nc = b->res_cap ? b->res_cap * 2 : 8;
        void *nr = realloc(b->res, nc * sizeof(*b->res)); if (!nr) return MYX_PKG_E_NOMEM;
        b->res = nr; b->res_cap = nc;
    }
    b->res[b->res_count].name = xstrdup(name);
    b->res[b->res_count].type = type;
    b->res[b->res_count].data = malloc(len ? len : 1);
    if (!b->res[b->res_count].name || !b->res[b->res_count].data) return MYX_PKG_E_NOMEM;
    if (len) memcpy(b->res[b->res_count].data, data, len);
    b->res[b->res_count].len = len;
    b->res_count++;
    return MYX_PKG_OK;
}

int myx_pkg_builder_add_binary(myx_pkg_builder *b, int abi, const char *soname,
                               uint16_t entry_abi, const uint8_t *lib, size_t len) {
    for (size_t i = 0; i < b->bin_count; i++)
        if (b->bins[i].abi == abi) return MYX_PKG_E_DUP; /* one library per ABI */
    if (b->bin_count == b->bin_cap) {
        size_t nc = b->bin_cap ? b->bin_cap * 2 : 4;
        void *nb = realloc(b->bins, nc * sizeof(*b->bins)); if (!nb) return MYX_PKG_E_NOMEM;
        b->bins = nb; b->bin_cap = nc;
    }
    b->bins[b->bin_count].abi = abi;
    snprintf(b->bins[b->bin_count].soname, sizeof(b->bins[b->bin_count].soname), "%s", soname);
    b->bins[b->bin_count].entry_abi = entry_abi;
    b->bins[b->bin_count].data = malloc(len ? len : 1);
    if (!b->bins[b->bin_count].data) return MYX_PKG_E_NOMEM;
    if (len) memcpy(b->bins[b->bin_count].data, lib, len);
    b->bins[b->bin_count].len = len;
    b->bin_count++;
    return MYX_PKG_OK;
}

static void w_u16(uint8_t *p, uint16_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
static void w_u32(uint8_t *p, uint32_t v){ p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }

int myx_pkg_builder_serialize(myx_pkg_builder *b, uint8_t **out, size_t *out_len) {
    if (!b->meta_count || b->bin_count == 0) return MYX_PKG_E_METADATA;

    uint16_t scount = 1 /*metadata*/ + (b->icon_len ? 1 : 0) + (b->res_count ? 1 : 0) + 1 /*binary*/;

    /* metadata payload */
    size_t meta_len = 2;
    for (size_t i = 0; i < b->meta_count; i++)
        meta_len += 2 + strlen(b->meta[i].key) + 2 + strlen(b->meta[i].val);
    uint8_t *meta = malloc(meta_len);
    if (!meta) return MYX_PKG_E_NOMEM;
    size_t mo = 0;
    w_u16(meta + mo, (uint16_t)b->meta_count); mo += 2;
    for (size_t i = 0; i < b->meta_count; i++) {
        size_t kl = strlen(b->meta[i].key), vl = strlen(b->meta[i].val);
        w_u16(meta + mo, (uint16_t)kl); mo += 2; memcpy(meta + mo, b->meta[i].key, kl); mo += kl;
        w_u16(meta + mo, (uint16_t)vl); mo += 2; memcpy(meta + mo, b->meta[i].val, vl); mo += vl;
    }

    /* resources payload */
    uint8_t *resb = NULL; size_t res_len = 0;
    if (b->res_count) {
        size_t table = 2;
        for (size_t i = 0; i < b->res_count; i++)
            table += 1 + 2 + strlen(b->res[i].name) + 1 + 4 + 4;
        res_len = table;
        for (size_t i = 0; i < b->res_count; i++) res_len += b->res[i].len;
        resb = calloc(1, res_len); if (!resb) { free(meta); return MYX_PKG_E_NOMEM; }
        size_t ro = 0;
        w_u16(resb + ro, (uint16_t)b->res_count); ro += 2;
        size_t data_base = table;
        size_t cur_off = 0;
        for (size_t i = 0; i < b->res_count; i++) {
            size_t nl = strlen(b->res[i].name);
            w_u16(resb + ro, (uint16_t)nl); ro += 2;
            memcpy(resb + ro, b->res[i].name, nl); ro += nl;
            resb[ro] = (uint8_t)b->res[i].type; ro += 1;
            resb[ro] = 0; /* compression none */ ro += 1;
            w_u32(resb + ro, (uint32_t)(data_base + cur_off)); ro += 4;
            w_u32(resb + ro, (uint32_t)b->res[i].len); ro += 4;
            memcpy(resb + data_base + cur_off, b->res[i].data, b->res[i].len);
            cur_off += b->res[i].len;
        }
    }

    /* binary payload */
    size_t btable = 2;
    for (size_t i = 0; i < b->bin_count; i++)
        btable += 1 + 2 + strlen(b->bins[i].soname) + 2 + 4 + 4;
    size_t bin_len = btable;
    for (size_t i = 0; i < b->bin_count; i++) bin_len += b->bins[i].len;
    uint8_t *binb = malloc(bin_len); if (!binb) { free(meta); free(resb); return MYX_PKG_E_NOMEM; }
    size_t bo = 0;
    w_u16(binb + bo, (uint16_t)b->bin_count); bo += 2;
    size_t bdata_base = btable; size_t bcur = 0;
    for (size_t i = 0; i < b->bin_count; i++) {
        size_t nl = strlen(b->bins[i].soname);
        binb[bo] = (uint8_t)b->bins[i].abi; bo += 1;
        w_u16(binb + bo, (uint16_t)nl); bo += 2;
        memcpy(binb + bo, b->bins[i].soname, nl); bo += nl;
        w_u16(binb + bo, b->bins[i].entry_abi); bo += 2;
        w_u32(binb + bo, (uint32_t)(bdata_base + bcur)); bo += 4;
        w_u32(binb + bo, (uint32_t)b->bins[i].len); bo += 4;
        memcpy(binb + bdata_base + bcur, b->bins[i].data, b->bins[i].len);
        bcur += b->bins[i].len;
    }

    /* layout: metadata, icon, resources, binary */
    size_t header_size = MYX_PKG_HEADER_SIZE + (size_t)scount * 44;
    size_t off_meta = header_size;
    size_t off_icon = off_meta + meta_len;
    size_t off_res  = off_icon + (b->icon_len ? b->icon_len : 0);
    size_t off_bin  = off_res + (b->res_count ? res_len : 0);
    size_t total = off_bin + bin_len;
    if (total > 0xFFFFFFFFu) { free(meta); free(resb); free(binb); return MYX_PKG_E_BOUNDS; }

    uint8_t *buf = malloc(total); if (!buf) { free(meta); free(resb); free(binb); return MYX_PKG_E_NOMEM; }
    memset(buf, 0, total);
    buf[0]='M'; buf[1]='Y'; buf[2]='X'; buf[3]='M';
    w_u16(buf+4, 1);                 /* format version */
    w_u16(buf+6, (uint16_t)header_size);
    w_u16(buf+8, 0);                 /* flags */
    w_u16(buf+10, scount);

    uint16_t types[4]; size_t offs[4]; size_t lens[4]; uint8_t *pl[4]; uint16_t nsec = 0;
    types[nsec]=SEC_METADATA; offs[nsec]=off_meta; lens[nsec]=meta_len; pl[nsec]=meta; nsec++;
    if (b->icon_len) { types[nsec]=SEC_ICON; offs[nsec]=off_icon; lens[nsec]=b->icon_len; pl[nsec]=b->icon; nsec++; }
    if (b->res_count) { types[nsec]=SEC_RESOURCES; offs[nsec]=off_res; lens[nsec]=res_len; pl[nsec]=resb; nsec++; }
    types[nsec]=SEC_BINARY; offs[nsec]=off_bin; lens[nsec]=bin_len; pl[nsec]=binb; nsec++;

    for (uint16_t i = 0; i < scount; i++) {
        size_t e = MYX_PKG_HEADER_SIZE + (size_t)i * 44;
        w_u16(buf + e + 0, types[i]);
        w_u32(buf + e + 2, (uint32_t)offs[i]);
        w_u32(buf + e + 6, (uint32_t)lens[i]);
    }
    for (uint16_t i = 0; i < scount; i++)
        memcpy(buf + offs[i], pl[i], lens[i]);

    /* per-section hashes */
    for (uint16_t i = 0; i < scount; i++) {
        size_t e = MYX_PKG_HEADER_SIZE + (size_t)i * 44;
        uint8_t h[MYX_SHA256_DIGEST_SIZE];
        myx_sha256(buf + offs[i], lens[i], h);
        memcpy(buf + e + 10, h, MYX_SHA256_DIGEST_SIZE);
    }
    /* whole-package hash (zero the stored field first) */
    memset(buf + 12, 0, MYX_SHA256_DIGEST_SIZE);
    uint8_t ph[MYX_SHA256_DIGEST_SIZE];
    myx_sha256(buf, total, ph);
    memcpy(buf + 12, ph, MYX_SHA256_DIGEST_SIZE);

    free(meta); free(resb); free(binb);
    *out = buf; *out_len = total;
    return MYX_PKG_OK;
}
