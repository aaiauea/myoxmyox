/* SPDX-License-Identifier: GPL-3.0-only */
/* test_package_e2e.c - tiny validator CLI used by the Python e2e tests.
 *
 * Usage: myxm_check <file.myxm> [abi]
 * Exit 0 = package opens cleanly through the C parser (prints metadata);
 * exit 1 = rejected (prints the error code + reason).
 * This is the C-side counterpart of tools/myxm-pack: the e2e test packs with
 * the Python tool and validates here, catching format-convention drift
 * between the two implementations.
 */
#include "myx_package.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: myxm_check <file.myxm> [abi]\n");
        return 2;
    }
    int abi = MYX_ABI_X86_64;
    if (argc >= 3) abi = atoi(argv[2]);

    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); fprintf(stderr, "empty file\n"); return 1; }
    uint8_t *buf = malloc((size_t)sz);
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(buf); return 2; }
    fclose(f);

    myx_package *pkg = NULL;
    int ec = 0;
    int r = myx_package_open(buf, (size_t)sz, abi, &pkg, &ec);
    if (r != MYX_PKG_OK) {
        printf("REJECTED code=%d (%s)\n", ec, myx_package_strerror(ec));
        free(buf);
        return 1;
    }
    /* NOTE: pkg borrows `buf`; it must stay alive until myx_package_close. */
    printf("VALID id=%s name=%s version=%s\n",
           myx_package_meta(pkg, "id"), myx_package_meta(pkg, "name"),
           myx_package_meta(pkg, "version"));
    printf("schema=%d license=%s deps=%zu\n", myx_package_schema(pkg),
           myx_package_license(pkg) ? myx_package_license(pkg) : "-",
           myx_package_dep_count(pkg));
    const uint8_t *lib = NULL; size_t len = 0; const char *son = NULL; uint16_t ea = 0;
    if (myx_package_binary(pkg, abi, &lib, &len, &son, &ea))
        printf("binary %s: %zu bytes (first=%02x)\n", son, len, len ? lib[0] : 0);
    const uint8_t *res = NULL; size_t rlen = 0; myx_res_type rt = MYX_RES_OTHER;
    if (myx_package_resource(pkg, "e2e_res", &res, &rlen, &rt))
        printf("resource e2e_res: %zu bytes (first=%02x)\n", rlen, rlen ? res[0] : 0);
    myx_package_close(pkg);
    free(buf);
    return 0;
}
