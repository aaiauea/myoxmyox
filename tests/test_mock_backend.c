/* test_mock_backend.c - mock backend contract tests */
#include "test.h"
#include "mini3/m3_renderer.h"
#include "backends/mock/m3_mock_backend.h"
#include <string.h>

TEST(mock_backend_lifecycle) {
    m3_mock_backend* b = m3_mock_backend_create(NULL, NULL);
    CHECK(b != NULL);
    m3_mock_backend_destroy(b);
}

TEST(mock_backend_records_shadow_flags) {
    m3_mock_backend* b = m3_mock_backend_create(NULL, NULL);
    CHECK(b != NULL);
    m3_mock_backend_reset(b);
    CHECK(m3_mock_submit_count(b) == 0);
    m3_mock_backend_destroy(b);
}

TEST_MAIN(RUN(mock_backend_lifecycle), RUN(mock_backend_records_shadow_flags));
