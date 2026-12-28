#include "app_ui.h"
#include "app_ui_internal.h"

#include "app_alarm.h"
#include "app_bme280.h"
#include "app_clock.h"
#include "app_config.h"
#include "app_display.h"
#include "app_light.h"
#include "app_sound.h"
#include "app_ui_effects.h"
#include "bsp_ldr.h"
#include "bsp_time.h"

#include <stddef.h>
#include <string.h>

#define APP_UI_CATHODE_POLL_MS 10U
#define AMBIENT_POLL_MS        100U
#define AMBIENT_HOLD_MS        1000U
#define AMBIENT_DEADBAND_PM    15U
#define AMBIENT_STEP_PM        10U

_Static_assert(
    APP_CFG_AMBIENT_DARK_PM < APP_CFG_AMBIENT_BRIGHT_PM && APP_CFG_AMBIENT_BRIGHT_PM <= 1000U,
    "Ambient endpoints must be ordered within the divider scale"
);
_Static_assert(
    APP_CFG_AMBIENT_MIN_PM >= 10U && APP_CFG_AMBIENT_MIN_PM <= NIXIE_BRIGHTNESS_MAX,
    "Automatic brightness must leave at least one percent for the display"
);

_Static_assert(
    APP_CFG_EXERCISE_STEP_MS >= APP_UI_CATHODE_POLL_MS && APP_CFG_EXERCISE_INTERVAL_MS > 0U,
    "Cathode exercise needs a positive interval and at least one poll per step"
);

_Static_assert(APP_CFG_ALERT_DARK_PM > 0U && APP_CFG_ALERT_DARK_PM <= NIXIE_BRIGHTNESS_MAX, "Invalid alert level");

static bool timer_visible;
static bool alert_visible;
static bool night;
static bool waking;
static uint32_t wake_ms;
static uint16_t display_limit_pm;

static enum {
    FN_IDLE,
    FN_CLOCK_HELD,
    FN_SYNC_ARMED,
} fn_state;

static const nixie_board_t* board;
static const app_display_layout_t* layout;
static screen_t screen;
static uint32_t screen_started_ms;
static uint32_t last_poll_ms;
static uint16_t digit_dot_elements;
static uint8_t digit_dot_count;
static bool initialized;
static bool view_started;
static bool manual;
static int8_t pending_step; /* Keep the requested direction until the first sample arrives. */
static uint8_t pending_menu_keys;
static bool transition_frame_present;
static bool temporary_frame_present;

static const ledfx_rgb_t sensor_colors[] = {
    [0] = APP_CFG_TEMPERATURE_RGB,
    [SCREEN_HUMIDITY - SCREEN_TEMPERATURE] = APP_CFG_HUMIDITY_RGB,
    [SCREEN_PRESSURE - SCREEN_TEMPERATURE] = APP_CFG_PRESSURE_RGB,
};

static struct {
    uint32_t last_start_ms;
    uint32_t step_started_ms;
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

/**
 * \brief           Convert the GL5528 divider scale to a brightness ceiling
 * \param[in]       light: Relative illumination in permille
 * \return          Limit in permille, saturated at the two calibration points
 */
static uint16_t prv_ambient_target(uint16_t light) {
    const uint32_t span = APP_CFG_AMBIENT_BRIGHT_PM - APP_CFG_AMBIENT_DARK_PM;
    const uint32_t range = NIXIE_BRIGHTNESS_MAX - APP_CFG_AMBIENT_MIN_PM;
    uint32_t offset;

    if (light <= APP_CFG_AMBIENT_DARK_PM) {
        return APP_CFG_AMBIENT_MIN_PM;
    }
    if (light >= APP_CFG_AMBIENT_BRIGHT_PM) {
        return NIXIE_BRIGHTNESS_MAX;
    }
    offset = light - APP_CFG_AMBIENT_DARK_PM;
    return (uint16_t)(APP_CFG_AMBIENT_MIN_PM + (offset * range + span / 2U) / span);
}

/**
 * \brief           Track averaged light independently of the current view
 * \param[in]       now: Monotonic time in milliseconds
 * \return          Smoothed limit in permille, independent of user and night settings
 */
static uint16_t prv_ambient_limit(uint32_t now) {
    static uint32_t last_poll;
    static uint32_t last_valid;
    static uint32_t last_step;
    static uint16_t target = APP_CFG_AMBIENT_MIN_PM;
    static uint16_t level = APP_CFG_AMBIENT_MIN_PM;

    if (now - last_poll >= AMBIENT_POLL_MS) {
        bsp_ldr_reading_t reading;

        last_poll = now;
        if (!bsp_ldr_get(&reading)) {
            /* A Flash write discards the current LDR window. Hold through short gaps. */
            target = now - last_valid < AMBIENT_HOLD_MS ? level : NIXIE_BRIGHTNESS_MAX;
        } else {
            uint16_t next = prv_ambient_target(reading.light_permille);

            last_valid = now;
            if (next == APP_CFG_AMBIENT_MIN_PM ||
                next == NIXIE_BRIGHTNESS_MAX ||
                next >= target + AMBIENT_DEADBAND_PM ||
                target >= next + AMBIENT_DEADBAND_PM) {
                target = next;
            }
        }
    }

    /* Exercise polls twice as often as the clock. Keep the same ramp in both views. */
    if (now - last_step >= APP_UI_POLL_MS) {
        last_step = now;
        if (level + AMBIENT_STEP_PM < target) {
            level += AMBIENT_STEP_PM;
        } else if (target + AMBIENT_STEP_PM < level) {
            level -= AMBIENT_STEP_PM;
        } else {
            level = target;
        }
    }
    return level;
}

/**
 * \brief           Combine automatic and night ceilings without changing the saved day levels
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_apply_brightness(uint32_t now) {
    const uint16_t* options = app_settings_schedule()->options;
    uint8_t light_limit = UINT8_MAX;

    display_limit_pm = NIXIE_BRIGHTNESS_MAX;
    if (options[UI_AMBIENT_DISPLAY] || options[UI_AMBIENT_LIGHT]) {
        uint16_t ambient = prv_ambient_limit(now);

        /* Keep tracking the sensor while the menu and temporary wake use daytime output. */
        if (!waking && !app_ui_menu_active()) {
            if (options[UI_AMBIENT_DISPLAY]) {
                display_limit_pm = ambient;
            }
            if (options[UI_AMBIENT_LIGHT]) {
                light_limit = (uint8_t)(((uint32_t)ambient * UINT8_MAX + 500U) / 1000U);
            }
        }
    }
    if (night && !waking) {
        if (options[UI_NIGHT_DISPLAY] < display_limit_pm) {
            display_limit_pm = options[UI_NIGHT_DISPLAY];
        }
        if (options[UI_NIGHT_LIGHT] < light_limit) {
            light_limit = (uint8_t)options[UI_NIGHT_LIGHT];
        }
    }
    app_light_set_limit(light_limit);
}

/**
 * \brief           Apply the ambient and scheduled brightness limits and temporary wake
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_schedule(uint32_t now) {
    bool was_dim = night && !waking;

    night = app_alarm_status()->night;
    if (night && app_ui_menu_active()) {
        waking = true;
        wake_ms = now;
    } else if (!night || (uint32_t)(now - wake_ms) >= APP_CFG_NIGHT_WAKE_MS) {
        waking = false;
    }
    if (was_dim != (night && !waking)) {
        screen = SCREEN_TIME;
        manual = false;
        pending_step = 0;
        screen_started_ms = now;
        prv_defer_cathode_exercise(now);
        app_ui_effect_reset();
    }
    prv_apply_brightness(now);
}

nixie_status_t app_ui_init(nixie_issue_t* issue) {
    const app_display_profile_t* profile = app_display_profile();
    app_display_status_t display_status;
    nixie_status_t result;

    initialized = false;
    view_started = false;
    screen_started_ms = bsp_time_ms();
    prv_schedule(screen_started_ms);
    if (!app_display_get_status(&display_status)) {
        return prv_report(issue, NIXIE_NOT_READY, UINT8_MAX);
    }
    result = prv_validate_layout(&profile->board, profile->layout, issue);
    if (result != NIXIE_OK) {
        return result;
    }
    board = &profile->board;
    layout = profile->layout;
    screen = SCREEN_TIME;
    manual = false;
    pending_step = 0;
    app_ui_menu_reset();
    temporary_frame_present = false;
    pending_menu_keys = 0U;
    fn_state = FN_IDLE;
    app_light_set_indicator(NULL);
    last_poll_ms = screen_started_ms - APP_UI_POLL_MS;
    prv_defer_cathode_exercise(screen_started_ms);
    cathode_exercise.frame_present = false;
    transition_frame_present = false;
    digit_dot_elements = 0U;
    digit_dot_count = 0U;
    for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
        uint8_t element_idx = layout->digits[idx];

        if ((prv_available_symbols(board->elements[element_idx].tube) & (1U << NIXIE_SYMBOL_DOT)) != 0U) {
            digit_dot_elements |= (uint16_t)(1U << element_idx);
            ++digit_dot_count;
        }
    }
    initialized = true;
    return NIXIE_OK;
}

/* A failed snapshot is transient. Readiness/range failures are explicit and
 * may blank time, without preventing independent sensor screens. */
static bool prv_read_clock(app_clock_datetime_t* datetime, bool* time_valid) {
    app_clock_status_t status = app_clock_get_status();

    *time_valid = status.rtc_ready && status.source_ready;
    if (*time_valid) {
        if (!app_clock_get(datetime)) {
            return false;
        }
        *time_valid = datetime->hour <= 23U && datetime->minute <= 59U && datetime->second <= 59U;
    }
    return true;
}

/**
 * \brief           Locate the upper point of the last separator
 * \return          Logical position for the active display width
 */
static uint8_t prv_numeric_top_point(void) {
    return layout->digit_count == APP_UI_TIME_HMS_DIGITS ? APP_DISPLAY_POINT_RIGHT_TOP : APP_DISPLAY_POINT_LEFT_TOP;
}

/**
 * \brief           Close the menu and resume the regular time screen
 * \param[in]       now: Monotonic time in milliseconds
 */
void app_ui_resume_time(uint32_t now) {
    timer_visible = false;
    wake_ms = now;
    app_ui_menu_reset();
    app_light_set_indicator(NULL);
    fn_state = FN_IDLE;
    pending_menu_keys = 0U;
    screen = SCREEN_TIME;
    manual = false;
    pending_step = 0;
    view_started = true;
    screen_started_ms = now;
    last_poll_ms = now - APP_UI_POLL_MS;
}

/**
 * \brief           Display an already running or paused countdown
 * \param[in]       now: Monotonic time in milliseconds
 */
void app_ui_show_timer(uint32_t now) {
    app_ui_resume_time(now);
    timer_visible = true;
}

/**
 * \brief           Route a debounced key event to the normal view or menu
 * \param[in]       key: Board-independent UI key
 * \param[in]       event: Press, long press or release
 */
void app_ui_handle_input(app_ui_key_t key, app_ui_event_t event) {
    uint32_t now;
    uint8_t key_mask;
    bool arrow;

    if ((unsigned)key >= APP_UI_KEY_COUNT || (unsigned)event > APP_UI_EVENT_LONG_PRESS) {
        return;
    }
    now = bsp_time_ms();
    key_mask = (uint8_t)(1U << key);
    arrow = key == APP_UI_KEY_LEFT || key == APP_UI_KEY_RIGHT;
    if (app_alarm_status()->ringing) {
        if (event == APP_UI_EVENT_PRESS) {
            app_alarm_dismiss();
            if (initialized) {
                alert_visible = false;
                app_ui_resume_time(now);
            }
        }
        return;
    }
    if (!initialized) {
        return;
    }
    if (night != app_alarm_status()->night) {
        prv_schedule(now);
    }
    if (event == APP_UI_EVENT_PRESS) {
        fn_state = FN_IDLE;
        if (night) {
            wake_ms = now;
            if (!waking) {
                waking = true;
                prv_apply_brightness(now);
                if (!timer_visible) {
                    app_ui_resume_time(now);
                }
                return;
            }
        }
        if (transition_frame_present) {
            app_ui_effect_reset();
        }
        if (cathode_exercise.requested || cathode_exercise.next_step != 0U) {
            prv_defer_cathode_exercise(now);
        }
        last_poll_ms = now - APP_UI_POLL_MS;
        if (!arrow) {
            pending_menu_keys |= key_mask;
        }
        if (timer_visible) {
            return;
        }
        if (app_ui_menu_active()) {
            app_ui_menu_input(key, event, now);
            if (arrow || app_ui_menu_editing()) {
                return; /* The editor sounds the result once the gesture is known. */
            }
        } else if (key == APP_UI_KEY_FN && screen == SCREEN_TIME) {
            fn_state = FN_CLOCK_HELD;
        } else if (arrow) {
            pending_step = key == APP_UI_KEY_RIGHT ? 1 : -1;
            view_started = true;
        }
        if (!night) {
            (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_DURATION_MS);
        }
        return;
    }
    if (arrow) {
        if (app_ui_menu_active() && event == APP_UI_EVENT_RELEASE) {
            app_ui_menu_input(key, event, now);
        }
        return;
    }
    if ((pending_menu_keys & key_mask) == 0U) {
        return;
    }
    last_poll_ms = now - APP_UI_POLL_MS;
    if (timer_visible) {
        pending_menu_keys &= (uint8_t)~key_mask;
        if (key == APP_UI_KEY_FN || event == APP_UI_EVENT_LONG_PRESS) {
            if (key == APP_UI_KEY_OK) {
                app_timer_reset();
            }
            app_ui_resume_time(now);
        } else {
            app_timer_toggle_pause();
        }
        return;
    }
    if (event == APP_UI_EVENT_LONG_PRESS && !night && !app_ui_menu_editing()) {
        (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_LONG_MS);
    }
    /* Only clock synchronization deliberately waits for release after a long press. */
    if (!app_ui_menu_active() && key == APP_UI_KEY_FN && event == APP_UI_EVENT_LONG_PRESS) {
        if (fn_state == FN_CLOCK_HELD) {
            fn_state = FN_SYNC_ARMED;
        }
        return;
    }
    pending_menu_keys &= (uint8_t)~key_mask;
    if (app_ui_menu_active()) {
        app_ui_menu_input(key, event, now);
    } else if (key == APP_UI_KEY_OK) {
        pending_step = 0;
        app_ui_menu_open(now, event == APP_UI_EVENT_LONG_PRESS);
    } else {
        if (fn_state == FN_SYNC_ARMED) {
            fn_state = FN_IDLE;
            if (!app_clock_round_minute()) {
                return;
            }
        }
        app_ui_resume_time(now);
    }
}

/**
 * \brief           Light an external point when present on the active panel
 * \param[in,out]   symbols: Logical symbols
 * \param[in]       point: Position in the layout
 */
void app_ui_set_point(uint8_t* symbols, uint8_t point) {
    uint8_t element_idx = layout->points[point];
    if (element_idx != NIXIE_CHANNEL_UNASSIGNED) {
        symbols[element_idx] = NIXIE_SYMBOL_ON;
    }
}

/**
 * \brief           Write a zero-padded numeric pair through the display layout
 * \param[in,out]   symbols: Logical symbols
 * \param[in]       position: First digit from the left
 * \param[in]       value: Pair in the range from 0 to 99
 */
void app_ui_put_pair(uint8_t* symbols, uint8_t position, uint8_t value) {
    symbols[layout->digits[position]] = value / 10U;
    symbols[layout->digits[position + 1U]] = value % 10U;
}

static uint16_t prv_render_time(uint8_t* symbols, const app_clock_datetime_t* datetime, bool time_valid) {
    uint16_t blink_elements = 0U;
    if (time_valid) {
        app_ui_put_pair(symbols, 0U, datetime->hour);
        app_ui_put_pair(symbols, APP_UI_DIGITS_PER_PAIR, datetime->minute);
        if (layout->digit_count == APP_UI_TIME_HMS_DIGITS) {
            app_ui_put_pair(symbols, APP_UI_TIME_HM_DIGITS, datetime->second);
        }
        for (uint8_t point_idx = 0U; point_idx < APP_DISPLAY_POINT_COUNT; ++point_idx) {
            uint8_t element_idx = layout->points[point_idx];
            if (element_idx != NIXIE_CHANNEL_UNASSIGNED) {
                app_ui_set_point(symbols, point_idx);
                blink_elements |= (uint16_t)(1U << element_idx);
            }
        }
    }
    return blink_elements;
}

/**
 * \brief           Check the panel for internal commas
 * \return          True when at least one digit supports a dot
 */
bool app_ui_has_dots(void) {
    return digit_dot_count != 0U;
}

/**
 * \brief           Advance the internal dots from left to right once per second
 * \param[in]       fraction_256: Elapsed fraction of the current second in 1/256 s ticks.
 * \param[in]       mode: Committed or previewed dot mode.
 * \return          Mask of the internal dots to light on the clock screen.
 */
static uint16_t prv_second_dots(uint8_t fraction_256, uint8_t mode) {
    uint16_t dots = 0U;
    uint8_t remaining;

    if (digit_dot_count == 0U || mode == APP_UI_DOTS_OFF) {
        return 0U;
    }
    remaining = (uint8_t)(1U + ((uint32_t)fraction_256 * digit_dot_count) / 256U);
    for (uint8_t idx = 0U; idx < layout->digit_count && remaining != 0U; ++idx) {
        uint16_t mask = (uint16_t)(1U << layout->digits[idx]);

        if ((digit_dot_elements & mask) != 0U) {
            if (mode == APP_UI_DOTS_PROGRESS || remaining == 1U) {
                dots |= mask;
            }
            --remaining;
        }
    }
    return dots;
}

/**
 * \brief           Right-align a value in the available digits
 * \param[in,out]   symbols: Logical symbols
 * \param[in]       value: Number to display
 * \param[in]       end: Exclusive end position
 * \return          True if the complete value fits
 */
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

/* Fractional values use one fewer position so their decimal boundary lines
 * up with the last external separator. Prefer an internal dot if present. */
static bool prv_render_number(uint8_t* symbols, uint16_t* dots, uint32_t value, bool fractional, bool negative) {
    uint8_t end = layout->digit_count - (fractional ? 1U : 0U);

    if (fractional) {
        const nixie_tube_t* tube;
        uint8_t integer_end = end - 1U;
        uint8_t fraction_element = layout->digits[integer_end];
        uint8_t dot_element = fraction_element;
        uint8_t bottom = prv_numeric_top_point() + 1U;
        bool internal;

        tube = board->elements[dot_element].tube;
        internal = tube->dot_before_digit && (digit_dot_elements & (1U << dot_element)) != 0U;
        if (!internal) {
            dot_element = layout->digits[integer_end - 1U];
            tube = board->elements[dot_element].tube;
            internal = !tube->dot_before_digit && (digit_dot_elements & (1U << dot_element)) != 0U;
        }
        if ((internal || layout->points[bottom] != NIXIE_CHANNEL_UNASSIGNED) &&
            prv_put_unsigned(symbols, value / 10U, integer_end)) {
            symbols[fraction_element] = (uint8_t)(value % 10U);
            if (internal) {
                *dots |= (uint16_t)(1U << dot_element);
            } else {
                app_ui_set_point(symbols, bottom);
            }
        } else {
            /* An integer fallback overwrites any digits written before overflow. */
            value = (value + 5U) / 10U;
            fractional = false;
        }
    }
    if (!fractional && !prv_put_unsigned(symbols, value, end)) {
        return false;
    }
    if (negative && value != 0U) {
        app_ui_set_point(symbols, prv_numeric_top_point());
    }
    return true;
}

/**
 * \brief           Synchronize LEDs with digits and internal commas in the accepted frame
 * \param[in]       frame: Candidate including both pulses of a crossfade
 * \return          Display publication status
 */
nixie_status_t app_ui_publish(const app_display_frame_t* frame) {
    nixie_status_t status = app_display_present(frame);
    uint16_t visible = 0U;

    if (status == NIXIE_OK) {
        for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
            uint8_t element = layout->digits[idx];

            if ((frame->dot_elements & (1U << element)) != 0U ||
                (frame->blend < UINT8_MAX && frame->symbols[element] < NIXIE_DIGIT_COUNT) ||
                (frame->blend != 0U && frame->blend_symbols[element] < NIXIE_DIGIT_COUNT)) {
                visible |= layout->digit_led_masks[idx];
            }
        }
        app_light_set_visible(visible);
    }
    return status;
}

/**
 * \brief           Present a non-animated frame and track temporary display content
 * \param[in]       frame: Logical display content.
 * \param[in]       temporary: Clear this view if the normal clock frame cannot replace it
 * \return          True when the display accepted the frame
 */
bool app_ui_present_view(const app_display_frame_t* frame, bool temporary) {
    nixie_status_t result = app_ui_publish(frame);

    if (result == NIXIE_OK || result == NIXIE_NOT_READY) {
        cathode_exercise.frame_present = false;
        transition_frame_present = false;
        temporary_frame_present = result == NIXIE_OK && temporary;
    }
    return result == NIXIE_OK;
}

/**
 * \brief           Erase temporary content when the regular view is unavailable
 */
static void prv_clear_temporary_frame(void) {
    if (cathode_exercise.frame_present || transition_frame_present || temporary_frame_present) {
        app_display_frame_t frame = {.element_count = board->element_count};

        memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
        if (app_ui_present_view(&frame, false)) {
            app_light_set_indicator(NULL);
        }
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
    if (!initialized || night || !prv_cathode_exercise_ready()) {
        return NIXIE_NOT_READY;
    }
    if (cathode_exercise.requested ||
        cathode_exercise.frame_present ||
        manual ||
        timer_visible ||
        app_alarm_status()->ringing ||
        app_ui_menu_active() ||
        pending_menu_keys != 0U) {
        return NIXIE_BUSY;
    }
    cathode_exercise.requested = true;
    return NIXIE_OK;
}

/**
 * \brief           Build the same cathode pattern for a scheduled run and its menu preview
 * \param[in,out]   frame: Blank output frame
 * \param[in]       mode: Exercise mode
 * \param[in]       step: Zero-based position in one pass
 * \param[in]       symbols: Steps per tube including the optional comma
 */
static void prv_exercise_frame(app_display_frame_t* frame, uint8_t mode, uint8_t step, uint8_t symbols) {
    uint8_t first;
    uint8_t end;
    uint8_t digit;

    if (mode == APP_UI_EXERCISE_TIME) {
        app_clock_datetime_t datetime;
        bool time_valid;

        if (prv_read_clock(&datetime, &time_valid)) {
            frame->blink_elements = prv_render_time(frame->symbols, &datetime, time_valid);
        }
    }
    digit = step % symbols;
    first = mode == APP_UI_EXERCISE_ALL ? 0U : step / symbols;
    end = mode == APP_UI_EXERCISE_ALL ? layout->digit_count : first + 1U;
    if (digit == NIXIE_DIGIT_COUNT) {
        frame->dot_elements = digit_dot_elements;
        if (mode != APP_UI_EXERCISE_ALL) {
            uint8_t element = layout->digits[first];

            frame->dot_elements &= (uint16_t)(1U << element);
            if (frame->dot_elements != 0U) {
                frame->symbols[element] = NIXIE_SYMBOL_BLANK;
            }
        }
    } else {
        for (uint8_t idx = first; idx < end; ++idx) {
            frame->symbols[layout->digits[idx]] = digit;
        }
    }
}

/**
 * \brief           Show the draft on sample digits without applying or storing the setting
 * \param[in]       draft: Temporary effect settings
 * \param[in]       elapsed: Preview time in milliseconds
 * \param[in]       seconds_only: Change just the last pair on a six-tube clock
 * \param[in]       exercise: Render a sample cathode pass
 */
void app_ui_preview_effect(const app_ui_effect_settings_t* draft, uint32_t elapsed, bool seconds_only, bool exercise) {
    app_display_frame_t frame = {.element_count = board->element_count, .use_profile_output = true};
    bool alternate = (elapsed / 1000U) % 2U != 0U;
    app_clock_datetime_t sample = {
        .hour = alternate && !seconds_only ? 20U : 12U,
        .minute = alternate && !seconds_only ? 1U : 34U,
        .second = alternate ? 0U : 59U,
        .fraction_256 = (uint8_t)((elapsed % 1000U) * 256U / 1000U),
    };

    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (exercise) {
        uint8_t symbols = NIXIE_DIGIT_COUNT + (digit_dot_count != 0U);
        uint8_t count = draft->exercise == APP_UI_EXERCISE_ALL ? symbols : symbols * layout->digit_count;

        prv_exercise_frame(&frame, draft->exercise, (elapsed / APP_CFG_EXERCISE_STEP_MS) % count, symbols);
        (void)app_ui_present_view(&frame, true);
        return;
    }
    frame.blink_elements = prv_render_time(frame.symbols, &sample, true);
    frame.dot_elements = prv_second_dots(sample.fraction_256, draft->dots);
    if (app_ui_effect_present(&frame, SCREEN_TIME, elapsed, draft, &transition_frame_present) == NIXIE_OK) {
        temporary_frame_present = true;
        cathode_exercise.frame_present = false;
    }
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
    uint8_t symbols = NIXIE_DIGIT_COUNT + (digit_dot_elements != 0U);
    uint8_t mode = step != 0U ? cathode_exercise.mode : app_settings_effects()->exercise;
    uint8_t step_count = mode == APP_UI_EXERCISE_ALL ? symbols : symbols * layout->digit_count;

    if (step == 0U &&
        !cathode_exercise.requested &&
        (cathode_exercise.frame_present ||
         manual ||
         pending_menu_keys != 0U ||
         screen != SCREEN_TIME ||
         now - cathode_exercise.last_start_ms < APP_CFG_EXERCISE_INTERVAL_MS)) {
        return false;
    }
    if (!prv_cathode_exercise_ready()) {
        prv_defer_cathode_exercise(now);
        return false;
    }
    if (step != 0U && now - cathode_exercise.step_started_ms < APP_CFG_EXERCISE_STEP_MS) {
        return true;
    }
    if (step == step_count) {
        cathode_exercise.next_step = 0U;
        return false;
    }

    frame = (app_display_frame_t){
        .element_count = board->element_count,
        .dimming_pm = NIXIE_BRIGHTNESS_MAX - display_limit_pm,
    };
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    prv_exercise_frame(&frame, mode, step, symbols);
    result = app_ui_publish(&frame);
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
        app_light_set_indicator(NULL);
        cathode_exercise.last_start_ms = now;
        cathode_exercise.mode = mode;
        app_ui_effect_reset();
    }
    cathode_exercise.step_started_ms = now;
    cathode_exercise.next_step = step + 1U;
    cathode_exercise.frame_present = true;
    transition_frame_present = false;
    temporary_frame_present = false;
    return true;
}

/**
 * \brief           Draw a countdown or flashing four-digit notification
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \param[in]       can_render: Whether the display is available
 */
static void prv_show_countdown_or_alert(uint32_t now, bool can_render) {
    app_display_frame_t frame = {.element_count = board->element_count};
    app_display_status_t display;
    const app_alarm_status_t* alarm = app_alarm_status();
    uint16_t seconds = (alarm->remaining_ms + 999U) / 1000U;
    uint16_t value = alarm->ringing ? alarm->value : (seconds / 60U) * 100U + seconds % 60U;
    uint16_t limit = display_limit_pm;

    if (!can_render) {
        return;
    }
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (!alarm->ringing || (now - alarm->started_ms) % 1000U < 500U) {
        app_ui_put_pair(frame.symbols, 0U, value / 100U);
        app_ui_put_pair(frame.symbols, APP_UI_DIGITS_PER_PAIR, value % 100U);
        app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
        if (alarm->ringing || alarm->timer == APP_TIMER_RUNNING) {
            app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_TOP);
        }
    }
    /* A timer may override zero day brightness only while awake.
     * Only a ringing alert may override the scheduled blackout. */
    if ((alarm->ringing && limit == 0U) ||
        ((alarm->ringing || !night || waking) && app_display_get_status(&display) && display.brightness_pm == 0U)) {
        frame.use_profile_output = true;
        limit = APP_CFG_ALERT_DARK_PM;
    }
    frame.dimming_pm = NIXIE_BRIGHTNESS_MAX - limit;
    (void)app_ui_present_view(&frame, true);
}

/**
 * \brief           Find the next candidate without touching the sensor
 * \param[in]       current: Starting screen
 * \param[in]       step: Signed manual direction or zero for automatic advance
 * \param[in]       date_valid: Whether the date can be shown
 * \return          Next enabled screen, with time always available
 */
static screen_t prv_next_screen(screen_t current, int8_t step, bool date_valid) {
    const uint16_t* options = app_settings_schedule()->options;

    do {
        current = step < 0 ? (screen_t)((current + SCREEN_COUNT - 1U) % SCREEN_COUNT)
                           : (screen_t)((current + 1U) % SCREEN_COUNT);
    } while (current != SCREEN_TIME &&
             ((step == 0 && options[current] == 0U) || (current == SCREEN_DATE && !date_valid)));
    return current;
}

/**
 * \brief           Prepare the next sensor view and commit navigation only when its data is ready
 * \param[in]       now: Monotonic time in milliseconds
 * \param[in]       date_valid: Whether the date can be shown
 * \param[in]       can_render: Whether the display is available
 * \param[out]      sample: Required readings when selecting a sensor screen
 * \return          True when a frame can be rendered
 */
static bool prv_select_screen(uint32_t now, bool date_valid, bool can_render, app_bme280_readings_t* sample) {
    const uint16_t* options = app_settings_schedule()->options;
    screen_t candidate = screen;
    uint32_t elapsed = now - screen_started_ms;
    uint32_t duration = manual ? APP_CFG_MANUAL_SCREEN_MS : (uint32_t)options[screen] * 1000U;
    bool blackout = night && !waking && options[UI_NIGHT_DISPLAY] == 0U && options[UI_NIGHT_LIGHT] == 0U;
    bool automatic = options[SCREEN_TIME] != 0U && (!night || (!waking && !blackout && options[UI_NIGHT_AUTO] != 0U));
    bool held = (pending_menu_keys & (1U << APP_UI_KEY_FN)) != 0U;
    bool advance = (!held && (manual || automatic) && elapsed >= duration) ||
                   (!manual && !automatic && screen != SCREEN_TIME) ||
                   (screen == SCREEN_DATE && !date_valid);

    if (pending_step != 0) {
        candidate = prv_next_screen(screen, pending_step, date_valid);
    } else if (advance) {
        candidate = manual || !automatic ? SCREEN_TIME : prv_next_screen(screen, 0, date_valid);
    } else if (can_render &&
               !manual &&
               automatic &&
               !held &&
               screen < SCREEN_TEMPERATURE &&
               duration - elapsed <= APP_CFG_BME280_PREFETCH_MS &&
               prv_next_screen(screen, 0, date_valid) >= SCREEN_TEMPERATURE) {
        (void)app_bme280_request();
    }

    if (can_render && candidate >= SCREEN_TEMPERATURE) {
        bool available;

        if (app_bme280_request()) {
            return false; /* Keep the accepted frame and retry on the next UI poll. */
        }
        available = app_bme280_get(sample);
        while (candidate >= SCREEN_TEMPERATURE &&
               (!available || (candidate == SCREEN_TEMPERATURE &&
                               sample->temperature_centi_c < 0 &&
                               layout->points[prv_numeric_top_point()] == NIXIE_CHANNEL_UNASSIGNED))) {
            candidate =
                pending_step == 0 && manual ? SCREEN_TIME : prv_next_screen(candidate, pending_step, date_valid);
        }
    }
    if (pending_step != 0 || advance || candidate != screen) {
        screen = candidate;
        manual = pending_step != 0;
        pending_step = 0;
        screen_started_ms = now;
    }
    return can_render;
}

/**
 * \brief           Refresh the selected view while honoring alert priority
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \param[in]       can_render: Whether the display is available
 */
static void prv_update_view(uint32_t now, bool can_render) {
    app_clock_datetime_t datetime;
    app_bme280_readings_t readings;
    const ledfx_rgb_t* indicator = NULL;
    app_display_frame_t frame = {
        .element_count = board->element_count,
        .dimming_pm = NIXIE_BRIGHTNESS_MAX - display_limit_pm,
    };
    bool time_valid = false;
    bool date_valid;
    bool formatted = true;

    if (alert_visible || timer_visible) {
        prv_show_countdown_or_alert(now, can_render);
        return;
    }
    if (app_ui_menu_active() || !view_started) {
        return;
    }
    if (!prv_read_clock(&datetime, &time_valid)) {
        if (can_render) {
            if (transition_frame_present) {
                app_ui_effect_reset();
            }
            prv_clear_temporary_frame();
        }
        return;
    }
    if (can_render && !night && pending_step == 0 && prv_run_cathode_exercise(now)) {
        return;
    }
    date_valid = time_valid && app_clock_datetime_is_valid(&datetime);
    if (!prv_select_screen(now, date_valid, can_render, &readings)) {
        return;
    }
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    switch (screen) {
        case SCREEN_DATE:
            app_ui_put_pair(frame.symbols, 0U, datetime.day);
            app_ui_put_pair(frame.symbols, APP_UI_DIGITS_PER_PAIR, datetime.month);
            app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
            if (layout->digit_count == APP_UI_TIME_HMS_DIGITS) {
                app_ui_put_pair(frame.symbols, 2U * APP_UI_DIGITS_PER_PAIR, (uint8_t)(datetime.year % 100U));
                app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_RIGHT_BOTTOM);
            }
            break;
        case SCREEN_TEMPERATURE: {
            int32_t temperature_centi = readings.temperature_centi_c;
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
                (readings.humidity_centi_percent + 5U) / 10U,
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
                (readings.pressure_centi_pa * 10U + 66661U) / 133322U,
                false,
                false
            );
            break;
        default:
            frame.blink_elements = prv_render_time(frame.symbols, &datetime, time_valid);
            if (time_valid) {
                frame.dot_elements = prv_second_dots(datetime.fraction_256, app_settings_effects()->dots);
            }
            break;
    }
    if (!formatted) {
        memset(frame.symbols, NIXIE_SYMBOL_BLANK, board->element_count);
        frame.dot_elements = 0U;
        frame.blink_elements = prv_render_time(frame.symbols, &datetime, time_valid);
    }
    if (formatted && screen >= SCREEN_TEMPERATURE && screen <= SCREEN_PRESSURE) {
        indicator = &sensor_colors[screen - SCREEN_TEMPERATURE];
    }
    if (night && !waking) {
        frame.blink_elements = 0U;
        if (screen == SCREEN_TIME) {
            frame.dot_elements = 0U;
        }
        if (app_ui_present_view(&frame, false)) {
            app_light_set_indicator(indicator);
        }
    } else if (app_ui_effect_present(&frame, formatted ? screen : SCREEN_TIME, now, NULL, &transition_frame_present) ==
               NIXIE_OK) {
        app_light_set_indicator(indicator);
        cathode_exercise.frame_present = false;
        temporary_frame_present = false;
    }
}

void app_ui_process(bool can_render) {
    uint32_t now;
    uint32_t poll_ms;
    bool poll;

    if (!initialized) {
        return;
    }
    now = bsp_time_ms();
    if (alert_visible != app_alarm_status()->ringing) {
        alert_visible = app_alarm_status()->ringing;
        app_ui_resume_time(now);
        prv_defer_cathode_exercise(now);
        if (alert_visible) {
            waking = false;
        }
    }
    if (!can_render) {
        app_light_set_visible(0U);
        app_light_set_indicator(NULL);
        prv_defer_cathode_exercise(now);
        app_ui_effect_reset();
        /* While the scan is stopped, replace the active plan before HV returns. */
        prv_clear_temporary_frame();
    }
    if (!view_started && can_render) {
        view_started = true;
        screen_started_ms = now;
        last_poll_ms = now - APP_UI_POLL_MS;
    }
    poll_ms = cathode_exercise.next_step != 0U ? APP_UI_CATHODE_POLL_MS : APP_UI_POLL_MS;
    poll = (uint32_t)(now - last_poll_ms) >= poll_ms;
    if (poll) {
        last_poll_ms = now;
        prv_schedule(now);
        prv_update_view(now, can_render);
    }
    if (app_ui_menu_active()) {
        app_ui_menu_process(now, poll, can_render);
    }
}
