/* The start rate and the limits, checked in test_board (S2 values) and test_board_s3 (built with
 * CONFIG_IDF_TARGET_ESP32S3, S3 values). Included by both; expects clean() and the CHECK macros. */
static void rate_start_checks(uint32_t min_rate, uint32_t default_rate)
{
    clean();
    CHECK_EQ(BOARD_RATE_MIN, min_rate);
    CHECK_EQ(BOARD_RATE_DEFAULT, default_rate);
    CHECK_EQ(BOARD_RATE_MAX, 983000u);
    CHECK_EQ(board_rate_start(), default_rate);                 /* nothing stored */
    CHECK_EQ(board_set_rate(307200), 0);
    CHECK_EQ(board_rate_start(), 307200u);                      /* stored and possible */
    CHECK_EQ(board_set_rate(983000), 0);
    CHECK_EQ(board_rate_start(), 983000u);
    CHECK_EQ(board_set_rate(min_rate), 0);
    CHECK_EQ(board_rate_start(), min_rate);                     /* the limit itself is allowed */
    CHECK_EQ(board_set_rate(min_rate - 1), 0);
    CHECK_EQ(board_rate_start(), default_rate);                 /* one under: not used */
    CHECK_EQ(board_set_rate(983001), 0);
    CHECK_EQ(board_rate_start(), default_rate);                 /* above the top: not used */
    CHECK_EQ(board_set_rate(38400), 0);                         /* what an older build stored */
    CHECK_EQ(board_rate_start(), min_rate <= 38400u ? 38400u : default_rate);
}
