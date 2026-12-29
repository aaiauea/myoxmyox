/* SPDX-License-Identifier: GPL-3.0-only */
/* test_dep.c - tiny shared library used as a bundled game dependency in the
 * schema-2 launcher test. It has no engine dependency and no game API use. */
#include <stdint.h>

int myx_test_dep_answer(void) { return 42; }
