#include "app_ui.h"

#include "app_bme280.h"
#include "app_clock.h"
#include "app_display.h"
#include "app_light.h"
#include "app_sound.h"
#include "app_ui_effects.h"
#include "bsp_time.h"

#include <stddef.h>
#include <string.h>

#define APP_UI_TIME_MS             40000U
#define APP_UI_INFO_MS             5000U
#define APP_UI_MANUAL_MS           10000U
#define APP_UI_POLL_MS             20U

#define APP_UI_CATHODE_INTERVAL_MS 300000U
#define APP_UI_CATHODE_POLL_MS     10U
#define APP_UI_CATHODE_STEP_MS     250U

_Static_assert(
    APP_DISPLAY_MAX_DIGITS*(NIXIE_DIGIT_COUNT + 1U) * APP_UI_CATHODE_STEP_MS <= APP_UI_TIME_MS,
    "Cathode exercise must fit the time screen"
);

#define APP_UI_SETTING_TIMEOUT_MS      10000U
#define APP_UI_SETTING_REPEAT_DELAY_MS 400U

#define APP_UI_BEEP_FREQ_HZ            2800U
#define APP_UI_BEEP_VOLUME             10U
#define APP_UI_BEEP_DURATION_MS        35U

typedef enum {
    SCREEN_TIME = 0,
    SCREEN_DATE,
    SCREEN_TEMPERATURE,
    SCREEN_HUMIDITY,
    SCREEN_PRESSURE,
    SCREEN_COUNT,
} screen_t;

typedef enum {
    SETTING_NONE = 0,
    SETTING_LIGHT_BRIGHTNESS,
    SETTING_LIGHT_SPEED,
    SETTING_LIGHT_PRIMARY,
    SETTING_LIGHT_SECONDARY,
    SETTING_COUNT,
} setting_id_t;

typedef struct {
    uint8_t minimum;
    uint8_t maximum;
    bool wrap;
} setting_range_t;

static const ledfx_rgb_t light_palette[] = {
    {255U, 80U, 8U},    /*  1: warm orange, startup primary */
    {255U, 144U, 0U},   /*  2: amber */
    {255U, 208U, 0U},   /*  3: yellow */
    {128U, 255U, 0U},   /*  4: lime */
    {0U, 255U, 0U},     /*  5: green */
    {0U, 255U, 128U},   /*  6: turquoise */
    {0U, 255U, 255U},   /*  7: cyan */
    {0U, 32U, 255U},    /*  8: blue, startup secondary */
    {128U, 0U, 255U},   /*  9: violet */
    {255U, 0U, 255U},   /* 10: magenta */
    {255U, 64U, 128U},  /* 11: pink */
    {255U, 0U, 0U},     /* 12: red */
    {255U, 214U, 160U}, /* 13: warm white */
    {255U, 255U, 255U}, /* 14: white */
    {192U, 216U, 255U}, /* 15: cool white */
    {0U, 0U, 0U},       /* 16: black */
};

#define APP_UI_LIGHT_COLOR_COUNT (sizeof(light_palette) / sizeof(light_palette[0]))

/* One numeric editor owns stepping, repeat, timeout and presentation.
 * Setting adapters below only read/write application values. */
static const setting_range_t setting_ranges[SETTING_COUNT] = {
    [SETTING_LIGHT_BRIGHTNESS] = {0U, UINT8_MAX, false},
    [SETTING_LIGHT_SPEED] = {0U, UINT8_MAX, false},
    [SETTING_LIGHT_PRIMARY] = {1U, APP_UI_LIGHT_COLOR_COUNT, true},
    [SETTING_LIGHT_SECONDARY] = {1U, APP_UI_LIGHT_COLOR_COUNT, true},
};

static const nixie_board_t* board;
static const app_display_layout_t* layout;
static screen_t screen;
static uint32_t screen_started_ms;
static uint32_t last_poll_ms;
static bool initialized;
static bool view_started;
static bool manual;
static setting_id_t setting;
static bool fn_short_pending;
static int8_t adjustment_direction;
static uint32_t setting_activity_ms;
static uint32_t setting_hold_started_ms;
static uint32_t setting_last_step_ms;
static bool transition_frame_present;

static struct {
    uint32_t last_start_ms;
    uint32_t step_started_ms;
    uint16_t dot_elements;
    uint8_t next_step; /* Zero while idle. */
    uint8_t mode;
    bool requested;
    bool frame_present; /* An exercise frame is still the accepted content. */
} cathode_exercise;

/**
 * \brief           Cancel the current exercise and restart the automatic interval
 * \param[in]       now: Monotonic time in milliseconds.
 */
static void prv_defer_cathode_exercise(uint32_t now) {
    cathode_exercise.last_start_ms = now;
    cathode_exercise.next_step = 0U;
    cathode_exercise.requested = false;
}

static nixie_status_t prv_report(nixie_issue_t* issue, nixie_status_t status, uint8_t element) {
    if (issue != NULL) {
        *issue = (nixie_issue_t){status, element};
    }
    return status;
}

static uint16_t prv_available_symbols(const nixie_tube_t* tube) {
    uint16_t mask = 0U;
    for (uint8_t symbol_idx = 0U; symbol_idx < tube->symbol_count; ++symbol_idx) {
        if (tube->symbols[symbol_idx].id < 16U) {
            mask |= (uint16_t)(1U << tube->symbols[symbol_idx].id);
        }
    }
    return mask;
}

static nixie_status_t prv_validate_layout(
    const nixie_board_t* board,
    const app_display_layout_t* layout,
    nixie_issue_t* issue
) {
    if (layout == NULL) {
        return prv_report(issue, NIXIE_INVALID_ARGUMENT, UINT8_MAX);
    }
    if ((layout->digit_count != APP_UI_TIME_HM_DIGITS && layout->digit_count != APP_UI_TIME_HMS_DIGITS) ||
        (layout->digit_count == APP_UI_TIME_HM_DIGITS &&
         (layout->points[APP_DISPLAY_POINT_RIGHT_TOP] != NIXIE_CHANNEL_UNASSIGNED ||
          layout->points[APP_DISPLAY_POINT_RIGHT_BOTTOM] != NIXIE_CHANNEL_UNASSIGNED))) {
        return prv_report(issue, NIXIE_INVALID_ARGUMENT, UINT8_MAX);
    }
    uint16_t used = 0U;
    uint16_t separator_anodes = 0U;
    uint16_t digit_anodes = 0U;
    for (uint8_t idx = 0U; idx < layout->digit_count + APP_DISPLAY_POINT_COUNT; ++idx) {
        bool digit = idx < layout->digit_count;
        uint8_t element_idx = digit ? layout->digits[idx] : layout->points[idx - layout->digit_count];
        if (!digit && element_idx == NIXIE_CHANNEL_UNASSIGNED) {
            continue;
        }
        if (element_idx >= board->element_count || (used & (1U << element_idx)) != 0U) {
            return prv_report(issue, NIXIE_INVALID_ARGUMENT, element_idx);
        }
        used |= (uint16_t)(1U << element_idx);
        uint16_t anode = (uint16_t)(1U << board->elements[element_idx].anode_channel);
        if (digit) {
            digit_anodes |= anode;
        } else {
            separator_anodes |= anode;
        }
        if ((separator_anodes & digit_anodes) != 0U) {
            return prv_report(issue, NIXIE_INVALID_WIRING, element_idx);
        }
        uint16_t required = digit ? (1U << NIXIE_DIGIT_COUNT) - 1U : 1U << NIXIE_SYMBOL_ON;
        if ((prv_available_symbols(board->elements[element_idx].tube) & required) != required) {
            return prv_report(issue, NIXIE_INVALID_SYMBOL, element_idx);
        }
    }
    return prv_report(issue, NIXIE_OK, UINT8_MAX);
}

nixie_status_t app_ui_init(nixie_issue_t* issue) {
    initialized = false;
    view_started = false;
    const app_display_profile_t* profile = app_display_profile();
    app_display_status_t display_status;
    if (!app_display_get_status(&display_status)) {
        return prv_report(issue, NIXIE_NOT_READY, UINT8_MAX);
    }
    nixie_status_t result = prv_validate_layout(&profile->board, profile->layout, issue);
    if (result != NIXIE_OK) {
        return result;
    }
    board = &profile->board;
    layout = profile->layout;
    screen = SCREEN_TIME;
    manual = false;
    setting = SETTING_NONE;
    fn_short_pending = false;
    adjustment_direction = 0;
    (void)app_light_set_preview(APP_LIGHT_PREVIEW_NONE);
    screen_started_ms = bsp_time_ms();
    last_poll_ms = screen_started_ms - APP_UI_POLL_MS;
    prv_defer_cathode_exercise(screen_started_ms);
    cathode_exercise.dot_elements = 0U;
    cathode_exercise.frame_present = false;
    transition_frame_present = false;
    app_ui_effect_reset();
    for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
        uint8_t element_idx = layout->digits[idx];

        if ((prv_available_symbols(board->elements[element_idx].tube) & (1U << NIXIE_SYMBOL_DOT)) != 0U) {
            cathode_exercise.dot_elements |= (uint16_t)(1U << element_idx);
        }
    }
    initialized = true;
    return NIXIE_OK;
}

/* A failed snapshot is transient. Readiness/range failures are explicit and
 * may blank time, without preventing independent sensor screens. */
static bool prv_read_clock(app_clock_datetime_t* datetime, bool* time_valid) {
    app_clock_status_t status;
    if (!app_clock_get_status(&status)) {
        return false;
    }
    *time_valid = status.rtc_ready && status.source_ready;
    if (*time_valid) {
        if (!app_clock_get(datetime)) {
            return false;
        }
        *time_valid = datetime->hour <= 23U && datetime->minute <= 59U && datetime->second <= 59U;
    }
    return true;
}

static uint8_t prv_numeric_top_point(void) {
    return layout->digit_count == APP_UI_TIME_HMS_DIGITS ? APP_DISPLAY_POINT_RIGHT_TOP : APP_DISPLAY_POINT_LEFT_TOP;
}

static bool prv_screen_available(screen_t candidate, bool date_valid, const app_bme280_readings_t* readings) {
    if (candidate == SCREEN_TIME) {
        return true;
    }
    if (candidate == SCREEN_DATE) {
        return date_valid;
    }
    if (readings == NULL) {
        return false;
    }
    return candidate != SCREEN_TEMPERATURE ||
           readings->temperature_centi_c >= 0 ||
           layout->points[prv_numeric_top_point()] != NIXIE_CHANNEL_UNASSIGNED;
}

static void prv_step_screen(int8_t direction) {
    uint32_t now = bsp_time_ms();
    app_bme280_readings_t readings;
    const app_bme280_readings_t* sample = app_bme280_get(&readings) ? &readings : NULL;
    app_clock_datetime_t datetime;
    bool time_valid = false;
    bool date_valid = prv_read_clock(&datetime, &time_valid) && time_valid && app_clock_datetime_is_valid(&datetime);
    if (!prv_screen_available(screen, date_valid, sample)) {
        screen = SCREEN_TIME;
    }
    for (uint8_t idx = 0U; idx < SCREEN_COUNT; ++idx) {
        screen = direction > 0 ? (screen_t)((screen + 1U) % SCREEN_COUNT)
                               : (screen_t)((screen + SCREEN_COUNT - 1U) % SCREEN_COUNT);
        if (prv_screen_available(screen, date_valid, sample)) {
            break;
        }
    }
    manual = true;
    view_started = true;
    screen_started_ms = now;
    last_poll_ms = now - APP_UI_POLL_MS;
}

static void prv_finish_adjustment(uint32_t now) {
    app_ui_effect_reset();
    setting = SETTING_NONE;
    adjustment_direction = 0;
    fn_short_pending = false;
    (void)app_light_set_preview(APP_LIGHT_PREVIEW_NONE);
    screen = SCREEN_TIME;
    manual = false;
    view_started = true;
    screen_started_ms = now;
    last_poll_ms = now - APP_UI_POLL_MS;
}

static void prv_step_light_effect(void) {
    app_light_status_t status;
    if (app_light_get_status(&status)) {
        ledfx_effect_t next = (ledfx_effect_t)((status.effect + 1U) % LEDFX_EFFECT_COUNT);
        (void)app_light_set_effect(next);
    }
}

static uint8_t prv_palette_index(ledfx_rgb_t color) {
    for (uint8_t idx = 0U; idx < APP_UI_LIGHT_COLOR_COUNT; ++idx) {
        if (light_palette[idx].r == color.r && light_palette[idx].g == color.g && light_palette[idx].b == color.b) {
            return idx + 1U;
        }
    }
    return 0U; /* Custom RGB from the CLI; do not change it just by entering. */
}

static bool prv_read_setting_value(setting_id_t id, uint8_t* value) {
    app_light_status_t status;
    if (!app_light_get_status(&status)) {
        return false;
    }
    switch (id) {
        case SETTING_LIGHT_BRIGHTNESS:
            *value = status.brightness;
            break;
        case SETTING_LIGHT_SPEED:
            *value = status.speed;
            break;
        case SETTING_LIGHT_PRIMARY:
            *value = prv_palette_index(status.primary);
            break;
        case SETTING_LIGHT_SECONDARY:
            *value = prv_palette_index(status.secondary);
            break;
        default:
            return false;
    }
    return true;
}

static bool prv_write_setting_value(setting_id_t id, uint8_t value) {
    if (id == SETTING_LIGHT_BRIGHTNESS) {
        return app_light_set_brightness(value);
    }
    if (id == SETTING_LIGHT_SPEED) {
        return app_light_set_speed(value);
    }
    app_light_status_t status;
    if ((id != SETTING_LIGHT_PRIMARY && id != SETTING_LIGHT_SECONDARY) ||
        value == 0U ||
        value > APP_UI_LIGHT_COLOR_COUNT ||
        !app_light_get_status(&status)) {
        return false;
    }
    if (id == SETTING_LIGHT_PRIMARY) {
        status.primary = light_palette[value - 1U];
    } else {
        status.secondary = light_palette[value - 1U];
    }
    return app_light_set_colors(status.primary, status.secondary);
}

static void prv_next_setting(uint32_t now) {
    setting_id_t next = (setting_id_t)(setting + 1U);
    if (next == SETTING_COUNT) {
        next = SETTING_LIGHT_BRIGHTNESS;
    }
    uint8_t value;
    if (!prv_read_setting_value(next, &value)) {
        return;
    }
    app_light_preview_t preview = APP_LIGHT_PREVIEW_NONE;
    if (next == SETTING_LIGHT_PRIMARY) {
        preview = APP_LIGHT_PREVIEW_PRIMARY;
    } else if (next == SETTING_LIGHT_SECONDARY) {
        preview = APP_LIGHT_PREVIEW_SECONDARY;
    }
    if (!app_light_set_preview(preview)) {
        return;
    }
    setting = next;
    adjustment_direction = 0;
    setting_activity_ms = now;
    view_started = true;
    last_poll_ms = now - APP_UI_POLL_MS;
}

static void prv_step_setting(int8_t direction) {
    uint8_t value;
    if (!prv_read_setting_value(setting, &value)) {
        return;
    }
    const setting_range_t* range = &setting_ranges[setting];
    if (value < range->minimum || value > range->maximum) {
        value = direction > 0 ? range->minimum : range->maximum;
    } else if (direction > 0) {
        value = value < range->maximum ? value + 1U : (range->wrap ? range->minimum : range->maximum);
    } else {
        value = value > range->minimum ? value - 1U : (range->wrap ? range->maximum : range->minimum);
    }
    (void)prv_write_setting_value(setting, value);
}

static void prv_repeat_adjustment(uint32_t now) {
    if (adjustment_direction == 0) {
        return;
    }
    /* Holding a key is activity even at the bounds. Keep unit steps;
     * accelerate only their rate and never replay missed steps in a burst. */
    setting_activity_ms = now;
    uint32_t held_ms = now - setting_hold_started_ms;
    uint32_t interval_ms = held_ms >= 2500U ? 20U : (held_ms >= 1200U ? 60U : 150U);
    if (held_ms >= APP_UI_SETTING_REPEAT_DELAY_MS && (uint32_t)(now - setting_last_step_ms) >= interval_ms) {
        prv_step_setting(adjustment_direction);
        setting_last_step_ms = now;
    }
}

void app_ui_handle_input(app_ui_key_t key, app_ui_event_t event) {
    if (!initialized || (unsigned)key >= APP_UI_KEY_COUNT) {
        return;
    }
    uint32_t now = bsp_time_ms();
    switch (event) {
        case APP_UI_EVENT_PRESS:
            if (transition_frame_present) {
                app_ui_effect_reset();
            }
            if (cathode_exercise.requested || cathode_exercise.next_step != 0U) {
                prv_defer_cathode_exercise(now);
                last_poll_ms = now - APP_UI_POLL_MS;
            }
            if (setting != SETTING_NONE) {
                setting_activity_ms = now;
            }
            if (key == APP_UI_KEY_FN) {
                fn_short_pending = true;
            } else if (setting != SETTING_NONE) {
                if (key == APP_UI_KEY_RIGHT || key == APP_UI_KEY_LEFT) {
                    adjustment_direction = key == APP_UI_KEY_RIGHT ? 1 : -1;
                    setting_hold_started_ms = now;
                    setting_last_step_ms = now;
                    prv_step_setting(adjustment_direction);
                } else if (key == APP_UI_KEY_OK) {
                    prv_finish_adjustment(now);
                }
            } else if (key == APP_UI_KEY_RIGHT) {
                prv_step_screen(1);
            } else if (key == APP_UI_KEY_LEFT) {
                prv_step_screen(-1);
            }
            (void)app_sound_beep(APP_UI_BEEP_FREQ_HZ, APP_UI_BEEP_VOLUME, APP_UI_BEEP_DURATION_MS);
            break;
        case APP_UI_EVENT_LONG_PRESS:
            if (setting != SETTING_NONE && (key == APP_UI_KEY_LEFT || key == APP_UI_KEY_RIGHT)) {
                /* Repeat is handled by process(); no hold beep in adjustment. */
                break;
            }
            if (key == APP_UI_KEY_FN && fn_short_pending) {
                /* A hold enters the editor. Consume RELEASE so it cannot
                 * also switch the effect or advance the first setting. */
                fn_short_pending = false;
                if (setting != SETTING_NONE) {
                    break;
                }
                prv_next_setting(now);
            }
            (void)app_sound_beep(APP_UI_BEEP_FREQ_HZ, APP_UI_BEEP_VOLUME, APP_UI_BEEP_DURATION_MS * 4U);
            break;
        case APP_UI_EVENT_RELEASE:
            if ((key == APP_UI_KEY_RIGHT && adjustment_direction > 0) ||
                (key == APP_UI_KEY_LEFT && adjustment_direction < 0)) {
                adjustment_direction = 0;
                setting_activity_ms = now;
            }
            if (key == APP_UI_KEY_FN && fn_short_pending) {
                fn_short_pending = false;
                if (setting != SETTING_NONE) {
                    prv_next_setting(now);
                } else {
                    prv_step_light_effect();
                }
            }
            break;
        default:
            break;
    }
}

static void prv_set_point(uint8_t* symbols, uint8_t point) {
    uint8_t element_idx = layout->points[point];
    if (element_idx != NIXIE_CHANNEL_UNASSIGNED) {
        symbols[element_idx] = NIXIE_SYMBOL_ON;
    }
}

static void prv_put_pair(uint8_t* symbols, uint8_t position, uint8_t value) {
    symbols[layout->digits[position]] = value / 10U;
    symbols[layout->digits[position + 1U]] = value % 10U;
}

static uint16_t prv_render_time(uint8_t* symbols, const app_clock_datetime_t* datetime, bool time_valid) {
    uint16_t blink_elements = 0U;
    if (time_valid) {
        prv_put_pair(symbols, 0U, datetime->hour);
        prv_put_pair(symbols, APP_UI_DIGITS_PER_PAIR, datetime->minute);
        if (layout->digit_count == APP_UI_TIME_HMS_DIGITS) {
            prv_put_pair(symbols, APP_UI_TIME_HM_DIGITS, datetime->second);
        }
        for (uint8_t point_idx = 0U; point_idx < APP_DISPLAY_POINT_COUNT; ++point_idx) {
            uint8_t element_idx = layout->points[point_idx];
            if (element_idx != NIXIE_CHANNEL_UNASSIGNED) {
                prv_set_point(symbols, point_idx);
                blink_elements |= (uint16_t)(1U << element_idx);
            }
        }
    }
    return blink_elements;
}

static bool prv_put_unsigned(uint8_t* symbols, uint32_t value, uint8_t end) {
    do {
        if (end == 0U) {
            return false;
        }
        symbols[layout->digits[--end]] = (uint8_t)(value % 10U);
        value /= 10U;
    } while (value != 0U);
    return true;
}

/* Fractional input is in tenths. Select an internal dot on the correct side
 * of its digit, then fall back to the last external lower point. */
static bool prv_render_number(uint8_t* symbols, uint16_t* dots, uint32_t value, bool fractional, bool negative) {
    uint8_t count = layout->digit_count;
    uint8_t position = count - 2U;
    uint8_t element_idx = layout->digits[position + 1U];
    const nixie_tube_t* tube = board->elements[element_idx].tube;
    bool internal = tube->dot_before_digit && (prv_available_symbols(tube) & (1U << NIXIE_SYMBOL_DOT)) != 0U;
    if (!internal) {
        element_idx = layout->digits[position];
        tube = board->elements[element_idx].tube;
        internal = !tube->dot_before_digit && (prv_available_symbols(tube) & (1U << NIXIE_SYMBOL_DOT)) != 0U;
    }
    uint8_t bottom = prv_numeric_top_point() + 1U;
    if (fractional && !internal) {
        position = count - 3U;
        uint32_t limit = 1U;
        for (uint8_t idx = 0U; idx <= position; ++idx) {
            limit *= 10U;
        }
        if (layout->points[bottom] == NIXIE_CHANNEL_UNASSIGNED || value / 10U >= limit) {
            value = (value + 5U) / 10U;
            fractional = false;
        }
    }
    if (fractional) {
        if (!prv_put_unsigned(symbols, value / 10U, position + 1U)) {
            return false;
        }
        symbols[layout->digits[position + 1U]] = (uint8_t)(value % 10U);
        if (internal) {
            *dots |= (uint16_t)(1U << element_idx);
        } else {
            prv_set_point(symbols, bottom);
        }
    } else if (!prv_put_unsigned(symbols, value, count)) {
        return false;
    }
    if (negative && value != 0U) {
        prv_set_point(symbols, prv_numeric_top_point());
    }
    return true;
}

/**
 * \brief           Replace any maintenance frame with ordinary UI content
 * \param[in]       frame: Logical display content.
 */
static void prv_present_view(const app_display_frame_t* frame) {
    nixie_status_t result = app_display_present(frame);

    if (result == NIXIE_OK || result == NIXIE_NOT_READY) {
        cathode_exercise.frame_present = false;
        transition_frame_present = false;
    }
}

/**
 * \brief           Erase a maintenance frame when the regular view is unavailable
 */
static void prv_clear_temporary_frame(void) {
    if (cathode_exercise.frame_present || transition_frame_present) {
        app_display_frame_t frame = {.element_count = board->element_count};

        memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
        prv_present_view(&frame);
    }
}

/**
 * \brief           Check whether the display can exercise cathodes using its current settings
 * \return          `true` while the display is running at nonzero brightness.
 */
static bool prv_cathode_exercise_ready(void) {
    app_display_status_t status;

    return app_display_get_status(&status) && status.running && status.brightness_pm != 0U;
}

/**
 * \brief           Request one cathode exercise cycle from the foreground
 * \return          `NIXIE_OK` if queued, `NIXIE_BUSY` if the UI is occupied,
 *                  or `NIXIE_NOT_READY` if the display cannot light the digits.
 */
nixie_status_t app_ui_request_cathode_exercise(void) {
    if (!initialized || !prv_cathode_exercise_ready()) {
        return NIXIE_NOT_READY;
    }
    if (cathode_exercise.requested ||
        cathode_exercise.frame_present ||
        manual ||
        setting != SETTING_NONE ||
        fn_short_pending) {
        return NIXIE_BUSY;
    }
    cathode_exercise.requested = true;
    return NIXIE_OK;
}

/**
 * \brief           Start or advance the cathode exercise using the normal display publication path
 * \param[in]       now: Monotonic time in milliseconds.
 * \return          `true` while the exercise owns the display.
 */
static bool prv_run_cathode_exercise(uint32_t now) {
    app_display_frame_t frame;
    nixie_status_t result;
    uint8_t step = cathode_exercise.next_step;
    uint8_t symbols = NIXIE_DIGIT_COUNT + (cathode_exercise.dot_elements != 0U);
    uint8_t mode = step != 0U ? cathode_exercise.mode : app_ui_get_effect_settings().exercise;
    uint8_t step_count = mode == APP_UI_EXERCISE_ALL ? symbols : symbols * layout->digit_count;
    uint8_t first;
    uint8_t end;
    uint8_t digit;

    if (step == 0U &&
        !cathode_exercise.requested &&
        (cathode_exercise.frame_present ||
         manual ||
         fn_short_pending ||
         screen != SCREEN_TIME ||
         now - cathode_exercise.last_start_ms < APP_UI_CATHODE_INTERVAL_MS ||
         now - screen_started_ms > APP_UI_TIME_MS - step_count * APP_UI_CATHODE_STEP_MS)) {
        return false;
    }
    if (!prv_cathode_exercise_ready()) {
        prv_defer_cathode_exercise(now);
        return false;
    }
    if (step != 0U && now - cathode_exercise.step_started_ms < APP_UI_CATHODE_STEP_MS) {
        return true;
    }
    if (step == step_count) {
        cathode_exercise.next_step = 0U;
        return false;
    }

    frame = (app_display_frame_t){.element_count = board->element_count};
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (mode == APP_UI_EXERCISE_TIME) {
        app_clock_datetime_t datetime;
        bool time_valid;

        if (prv_read_clock(&datetime, &time_valid)) {
            frame.blink_elements = prv_render_time(frame.symbols, &datetime, time_valid);
        }
    }
    digit = step % symbols;
    first = mode == APP_UI_EXERCISE_ALL ? 0U : step / symbols;
    end = mode == APP_UI_EXERCISE_ALL ? layout->digit_count : first + 1U;
    if (digit == NIXIE_DIGIT_COUNT) {
        frame.dot_elements = cathode_exercise.dot_elements;
        if (mode != APP_UI_EXERCISE_ALL) {
            uint8_t element = layout->digits[first];

            frame.dot_elements &= (uint16_t)(1U << element);
            if (frame.dot_elements != 0U) {
                frame.symbols[element] = NIXIE_SYMBOL_BLANK;
            }
        }
    } else {
        for (uint8_t idx = first; idx < end; ++idx) {
            frame.symbols[layout->digits[idx]] = digit;
        }
    }
    result = app_display_present(&frame);
    if (result == NIXIE_BUSY) {
        /* The frame has not been accepted yet. Retry this step at the next poll. */
        return true;
    }
    if (result != NIXIE_OK) {
        prv_defer_cathode_exercise(now);
        return false;
    }
    cathode_exercise.requested = false;
    if (step == 0U) {
        cathode_exercise.last_start_ms = now;
        cathode_exercise.mode = mode;
        app_ui_effect_reset();
    }
    cathode_exercise.step_started_ms = now;
    cathode_exercise.next_step = step + 1U;
    cathode_exercise.frame_present = true;
    transition_frame_present = false;
    return true;
}

static void prv_show_setting(void) {
    uint8_t value;
    if (!prv_read_setting_value(setting, &value)) {
        prv_clear_temporary_frame();
        return;
    }
    app_display_frame_t frame = {.element_count = board->element_count};
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    frame.symbols[layout->digits[0]] = (uint8_t)setting;
    (void)prv_put_unsigned(frame.symbols, value, layout->digit_count);
    prv_present_view(&frame);
}

static void prv_update_view(uint32_t now, bool can_render) {
    app_clock_datetime_t datetime;
    bool time_valid;
    if (!prv_read_clock(&datetime, &time_valid)) {
        if (can_render) {
            if (transition_frame_present) {
                app_ui_effect_reset();
            }
            prv_clear_temporary_frame();
        }
        return;
    }
    bool date_valid = time_valid && app_clock_datetime_is_valid(&datetime);
    app_bme280_readings_t readings;
    const app_bme280_readings_t* sample = app_bme280_get(&readings) ? &readings : NULL;
    uint32_t duration = manual ? APP_UI_MANUAL_MS : (screen == SCREEN_TIME ? APP_UI_TIME_MS : APP_UI_INFO_MS);
    if ((uint32_t)(now - screen_started_ms) >= duration ||
        (manual && !prv_screen_available(screen, date_valid, sample))) {
        screen = manual ? SCREEN_TIME : (screen_t)((screen + 1U) % SCREEN_COUNT);
        manual = false;
        screen_started_ms = now;
    }
    screen_t shown = prv_screen_available(screen, date_valid, sample) ? screen : SCREEN_TIME;
    if (!can_render) {
        return;
    }
    app_display_frame_t frame = {.element_count = board->element_count};
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    bool formatted = true;
    switch (shown) {
        case SCREEN_DATE:
            prv_put_pair(frame.symbols, 0U, datetime.day);
            prv_put_pair(frame.symbols, APP_UI_DIGITS_PER_PAIR, datetime.month);
            prv_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
            if (layout->digit_count == APP_UI_TIME_HMS_DIGITS) {
                prv_put_pair(frame.symbols, 2U * APP_UI_DIGITS_PER_PAIR, (uint8_t)(datetime.year % 100U));
                prv_set_point(frame.symbols, APP_DISPLAY_POINT_RIGHT_BOTTOM);
            }
            break;
        case SCREEN_TEMPERATURE: {
            int32_t temperature_centi = sample->temperature_centi_c;
            uint32_t magnitude = temperature_centi < 0 ? 0U - (uint32_t)temperature_centi : (uint32_t)temperature_centi;
            formatted = prv_render_number(
                frame.symbols,
                &frame.dot_elements,
                (magnitude + 5U) / 10U,
                true,
                temperature_centi < 0
            );
            break;
        }
        case SCREEN_HUMIDITY:
            formatted = prv_render_number(
                frame.symbols,
                &frame.dot_elements,
                (sample->humidity_centi_percent + 5U) / 10U,
                true,
                false
            );
            break;
        case SCREEN_PRESSURE:
            /* Integer mmHg, using 133.322 Pa/mmHg. Bosch pressure is Pa * 100;
             * the bounded sensor range keeps this multiplication within uint32. */
            formatted = prv_render_number(
                frame.symbols,
                &frame.dot_elements,
                (sample->pressure_centi_pa * 10U + 66661U) / 133322U,
                false,
                false
            );
            break;
        default:
            frame.blink_elements = prv_render_time(frame.symbols, &datetime, time_valid);
            break;
    }
    if (!formatted) {
        memset(frame.symbols, NIXIE_SYMBOL_BLANK, board->element_count);
        frame.dot_elements = 0U;
        frame.blink_elements = prv_render_time(frame.symbols, &datetime, time_valid);
    }
    if (app_ui_effect_present(&frame, (uint8_t)shown, shown == SCREEN_TIME, now, &transition_frame_present) ==
        NIXIE_OK) {
        cathode_exercise.frame_present = false;
    }
}

void app_ui_process(bool can_render) {
    uint32_t now;
    uint32_t poll_ms;

    if (!initialized) {
        return;
    }
    now = bsp_time_ms();
    if (!can_render) {
        prv_defer_cathode_exercise(now);
        app_ui_effect_reset();
        /* While the scan is stopped, replace the active plan before HV returns. */
        prv_clear_temporary_frame();
    }
    if (setting != SETTING_NONE) {
        prv_repeat_adjustment(now);
        if ((uint32_t)(now - setting_activity_ms) >= APP_UI_SETTING_TIMEOUT_MS) {
            prv_finish_adjustment(now);
        }
    }
    if (!view_started) {
        if (!can_render) {
            return;
        }
        view_started = true;
        screen_started_ms = now;
        last_poll_ms = now - APP_UI_POLL_MS;
    }
    /* Poll the active cycle at a cadence that divides the 250 ms step evenly. */
    poll_ms = cathode_exercise.next_step != 0U ? APP_UI_CATHODE_POLL_MS : APP_UI_POLL_MS;
    if ((uint32_t)(now - last_poll_ms) < poll_ms) {
        return;
    }
    last_poll_ms = now;
    if (setting != SETTING_NONE) {
        if (can_render) {
            prv_show_setting();
        }
        return;
    }
    if (can_render && prv_run_cathode_exercise(now)) {
        return;
    }
    prv_update_view(now, can_render);
}
