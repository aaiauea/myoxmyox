/* SPDX-License-Identifier: GPL-3.0-only */
/* test_dep_b.c - bundled-dependency fixture B. It depends on fixture A, which
 * gives it a DT_NEEDED entry for libmyx_test_dep_a.so. */
int myx_test_dep_a_value(void);
int myx_test_dep_b_value(void) { return myx_test_dep_a_value() + 1; }
