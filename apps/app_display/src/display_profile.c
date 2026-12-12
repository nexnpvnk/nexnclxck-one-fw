#include "display_profile.h"

#include "app_config.h"

_Static_assert(
    APP_CFG_DISPLAY_BRIGHTNESS_PM > 0U && APP_CFG_DISPLAY_BRIGHTNESS_PM <= NIXIE_BRIGHTNESS_MAX,
    "The factory brightness must keep the menu visible"
);

/* EDIT THIS FILE to describe the actual upper board. All channel numbers refer
 * to ANODE_n/CATHODE_n in .ioc, NOT to GPIO bits or tube package pin numbers.
 * UNASSIGNED is deliberately invalid: do not replace it with guessed wiring. */

/* Local cathodes 0..9 mean digit electrodes, index 10 means the IN-12B comma.
 * The first ten entries are also the complete symbol set of IN-12A. */
static const nixie_symbol_t in12_symbols[] = {
    {0U, 0U},
    {1U, 1U},
    {2U, 2U},
    {3U, 3U},
    {4U, 4U},
    {5U, 5U},
    {6U, 6U},
    {7U, 7U},
    {8U, 8U},
    {9U, 9U},
    {NIXIE_SYMBOL_DOT, NIXIE_DIGIT_COUNT},
};

const nixie_tube_t display_tube_in12a = {
    .name = "IN-12A",
    .cathode_count = NIXIE_DIGIT_COUNT,
    .symbols = in12_symbols,
    .symbol_count = NIXIE_DIGIT_COUNT,
};

const nixie_tube_t display_tube_in12b = {
    .name = "IN-12B",
    .cathode_count = NIXIE_DIGIT_COUNT + 1U,
    .symbols = in12_symbols,
    .symbol_count = sizeof(in12_symbols) / sizeof(in12_symbols[0]),
    .dot_before_digit = true,
};

static const nixie_symbol_t separator_symbols[] = {{NIXIE_SYMBOL_ON, 0U}};
static const nixie_tube_t separator = {
    .name = "INS-1",
    .cathode_count = 1U,
    .symbols = separator_symbols,
    .symbol_count = 1U,
};

/* REQUIRED: CATHODE_n connected to digits 0,1,2,3,4,5,6,7,8,9,comma respectively.
 * Share this table only if all digit sockets really have the same connections.
 * For different wiring, make another table and point the relevant socket at it.
 * IN-12A uses the first ten entries and has no internal comma. */
static const uint8_t in12_cathode_channels[] = {
    12, /* digit 0 */
    14, /* digit 1 */
    11, /* digit 2 */
    6,  /* digit 3 */
    5,  /* digit 4 */
    1,  /* digit 5 */
    0,  /* digit 6 */
    2,  /* digit 7 */
    4,  /* digit 8 */
    9,  /* digit 9 */
    15, /* internal comma, IN-12B only */
};

/* Four separately ballasted points share A2 and one scan slot.
 * Element order: right top, right bottom, left top, left bottom. */
static const uint8_t separator_channels[] = {3U, 13U, 7U, 10U};

static const nixie_element_t upper_board[] = {
    {.tube = &display_tube_in12b, .anode_channel = 6, .cathode_channels = in12_cathode_channels}, /* digit, leftmost */
    {.tube = &display_tube_in12b, .anode_channel = 5, .cathode_channels = in12_cathode_channels},
    {.tube = &display_tube_in12b, .anode_channel = 4, .cathode_channels = in12_cathode_channels},
    {.tube = &display_tube_in12b, .anode_channel = 3, .cathode_channels = in12_cathode_channels},
    {.tube = &display_tube_in12b, .anode_channel = 1, .cathode_channels = in12_cathode_channels},
    {.tube = &display_tube_in12b, .anode_channel = 0, .cathode_channels = in12_cathode_channels}, /* digit, rightmost */
    {.tube = &separator, .anode_channel = 2, .cathode_channels = &separator_channels[0]},
    {.tube = &separator, .anode_channel = 2, .cathode_channels = &separator_channels[1]},
    {.tube = &separator, .anode_channel = 2, .cathode_channels = &separator_channels[2]},
    {.tube = &separator, .anode_channel = 2, .cathode_channels = &separator_channels[3]},
};

_Static_assert(
    sizeof(upper_board) / sizeof(upper_board[0]) <= NIXIE_MAX_ELEMENTS,
    "The upper board must fit in a display frame"
);

/* Physical positions on the upper board, independent of the current UI screen. */
static const app_display_layout_t upper_board_layout = {
    .digit_count = 6U,
    .digits = {0U, 1U, 2U, 3U, 4U, 5U},
    .points =
        {
            [APP_DISPLAY_POINT_LEFT_TOP] = 8U,     /* C7 */
            [APP_DISPLAY_POINT_LEFT_BOTTOM] = 9U,  /* C10 */
            [APP_DISPLAY_POINT_RIGHT_TOP] = 6U,    /* C3 */
            [APP_DISPLAY_POINT_RIGHT_BOTTOM] = 7U, /* C13 */
        },
    /* Two consecutive chain positions per digit, with LED 0 under the rightmost digit. */
    .digit_led_masks = {0x0C00U, 0x0300U, 0x00C0U, 0x0030U, 0x000CU, 0x0003U},
};

/* IN-12 stack order from AlexGyver NixieClock v2.5, independent of channel wiring. */
static const uint8_t in12_digit_depth_order[] = {1U, 6U, 2U, 7U, 5U, 0U, 4U, 9U, 8U, 3U};
_Static_assert(sizeof(in12_digit_depth_order) == NIXIE_DIGIT_COUNT, "Depth order must include every decimal digit");

const app_display_profile_t display_default_profile = {
    .digit_depth_order = in12_digit_depth_order,
    .led_count = 12U,
    .board =
        {
            .name = "6 x IN-12 + 4 INS-1 (shared A2)",
            .elements = upper_board,
            .element_count = sizeof(upper_board) / sizeof(upper_board[0]),
        },
    .layout = &upper_board_layout,
    /* Wait for the TLP127 anode switch to turn off before changing cathodes. */
    .timing =
        {
            .refresh_rate_hz = 120U,
            .blanking_time_us = 600U,
        },
    .brightness_pm = APP_CFG_DISPLAY_BRIGHTNESS_PM,
    /* PWM ceilings per ANODE_n, 0..1000; A2 controls all four separator points.
     * All elements sharing an anode have the same PWM brightness.
     * Entries for unused/unavailable anodes have no effect. */
    .anode_brightness_pm =
        {
            [0] = NIXIE_BRIGHTNESS_MAX,
            [1] = NIXIE_BRIGHTNESS_MAX,
            [2] = NIXIE_BRIGHTNESS_MAX,
            [3] = NIXIE_BRIGHTNESS_MAX,
            [4] = NIXIE_BRIGHTNESS_MAX,
            [5] = NIXIE_BRIGHTNESS_MAX,
            [6] = NIXIE_BRIGHTNESS_MAX,
            [7] = NIXIE_BRIGHTNESS_MAX,
        },
};
