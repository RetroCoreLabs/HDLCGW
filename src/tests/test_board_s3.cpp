/* PC test of the S3 line rate limits in common/board.cpp: built with CONFIG_IDF_TARGET_ESP32S3 so
 * the S3 values apply (see the comment above BOARD_RATE_MIN in common/board.h, BUGS.md B7).
 * Same ESP32 stand-ins as test_board. */
#include <string>
#include "board.h"
#include "board_idf.h"
#include "test_util.h"

static void clean(void)
{
    stub_nvs_erase_all();
}

#include "rate_start_checks.h"
#include "hello_text_checks.h"

int main(void)
{
    rate_start_checks(78125u, 307200u);
    CHECK(strcmp(board_chip(), "esp32s3") == 0);   /* the release file names: XMSGGW-esp32s3.bin */
    hello_text_checks("LOLIN S3 Mini");
    TEST_DONE();
}
