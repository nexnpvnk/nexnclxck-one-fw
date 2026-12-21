#include "app_ui.h"
#include "app_ui_internal.h"

#include "app_bme280.h"
#include "app_clock.h"
#include "app_config.h"
#include "app_display.h"
#include "app_hv.h"
#include "app_light.h"
#include "app_sound.h"
#include "app_ui_effects.h"
#include "bsp_settings.h"
#include "bsp_time.h"
#include "bsp_ws2812.h"

#include <stddef.h>
#include <string.h>

#define APP_UI_SECONDS_PER_MINUTE 60U
#define APP_UI_CATHODE_POLL_MS    10U
#define UI_SAVE_RETRY_MS          1000U
_Static_assert(
    APP_CFG_EXERCISE_STEP_MS >= APP_UI_CATHODE_POLL_MS && APP_CFG_EXERCISE_INTERVAL_MS > 0U,
    "Cathode exercise needs a positive interval and at least one poll per step"
);

/* Keep the three original effect bytes. In old records the upper bits are zero.
 * A zero seconds code inherits the stored main mode when loading a record. */
#define UI_POINTS_BITS   4U
#define UI_EXERCISE_BITS 2U
_Static_assert(
    APP_UI_POINTS_COUNT <= (1U << UI_POINTS_BITS) && APP_UI_DOTS_COUNT <= (1U << (8U - UI_POINTS_BITS)),
    "Separator and dot codes must fit a byte"
);
_Static_assert(
    APP_UI_EXERCISE_COUNT <= (1U << UI_EXERCISE_BITS) && APP_UI_EFFECT_COUNT < (1U << (8U - UI_EXERCISE_BITS)),
    "Exercise and seconds codes must fit a byte"
);

/* The first five options follow screen_t. Never store temporary brightness limits or previews. */
typedef struct {
    uint16_t options[UI_OPTION_COUNT];
    uint16_t brightness_pm;
    int16_t ppm;
    uint8_t transition;
    uint8_t points_dots;
    uint8_t exercise_seconds;
    app_sound_settings_t sound;
    ledfx_rgb_t primary;
    ledfx_rgb_t secondary;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
} preferences_t;

_Static_assert(sizeof(preferences_t) == 40U, "Settings must have a fixed layout without padding");
_Static_assert(
    APP_CFG_AUTO_TIME_S <= 9999U &&
        APP_CFG_AUTO_DATE_S <= 99U &&
        APP_CFG_AUTO_TEMPERATURE_S <= 99U &&
        APP_CFG_AUTO_HUMIDITY_S <= 99U &&
        APP_CFG_AUTO_PRESSURE_S <= 99U,
    "Factory screen durations must fit the menu fields"
);
_Static_assert(
    APP_CFG_NIGHT_START_HHMM <= 2359U &&
        APP_CFG_NIGHT_START_HHMM % 100U < 60U &&
        APP_CFG_NIGHT_END_HHMM <= 2359U &&
        APP_CFG_NIGHT_END_HHMM % 100U < 60U,
    "Night boundaries must be valid decimal HHMM values"
);
_Static_assert(APP_CFG_NIGHT_ENABLED <= 1U && APP_CFG_NIGHT_AUTO_ENABLED <= 1U, "Night switches must be 0 or 1");
_Static_assert(
    APP_CFG_NIGHT_DISPLAY_PM <= NIXIE_BRIGHTNESS_MAX && APP_CFG_NIGHT_LIGHT_BRIGHTNESS <= UINT8_MAX,
    "Night limits must fit the display and lighting scales"
);
_Static_assert(APP_CFG_RTC_TRIM_PPM >= -487 && APP_CFG_RTC_TRIM_PPM <= 488, "RTC trim outside the calibration range");

/* Keep the last confirmed values for peripherals that are unavailable this boot. */
static preferences_t preferences = {
    .options =
        {
            [SCREEN_TIME] = APP_CFG_AUTO_TIME_S,
            [SCREEN_DATE] = APP_CFG_AUTO_DATE_S,
            [SCREEN_TEMPERATURE] = APP_CFG_AUTO_TEMPERATURE_S,
            [SCREEN_HUMIDITY] = APP_CFG_AUTO_HUMIDITY_S,
            [SCREEN_PRESSURE] = APP_CFG_AUTO_PRESSURE_S,
            [UI_NIGHT_ENABLED] = APP_CFG_NIGHT_ENABLED,
            [UI_NIGHT_START] = APP_CFG_NIGHT_START_HHMM,
            [UI_NIGHT_END] = APP_CFG_NIGHT_END_HHMM,
            [UI_NIGHT_DISPLAY] = APP_CFG_NIGHT_DISPLAY_PM,
            [UI_NIGHT_LIGHT] = APP_CFG_NIGHT_LIGHT_BRIGHTNESS,
            [UI_NIGHT_AUTO] = APP_CFG_NIGHT_AUTO_ENABLED,
        },
    .brightness_pm = APP_CFG_DISPLAY_BRIGHTNESS_PM,
    .sound = {.enabled = APP_CFG_SOUND_ENABLED, .volume_percent = APP_CFG_SOUND_VOLUME_PERCENT},
    .primary = APP_CFG_LIGHT_PRIMARY,
    .secondary = APP_CFG_LIGHT_SECONDARY,
    .effect = APP_CFG_LIGHT_EFFECT,
    .speed = APP_CFG_LIGHT_SPEED,
    .brightness = APP_CFG_LIGHT_BRIGHTNESS,
};

/* The last options word stores night auto in bit 0, chime in bit 1,
 * alarm enable in bit 2 and decimal HHMM + 1 in bits 3..15. */
_Static_assert(APP_CFG_ALARM_HHMM <= 2359U && APP_CFG_ALARM_HHMM % 100U < 60U, "Invalid alarm time");
_Static_assert(APP_CFG_ALERT_DARK_PM > 0U && APP_CFG_ALERT_DARK_PM <= NIXIE_BRIGHTNESS_MAX, "Invalid alert level");
_Static_assert(
    APP_CFG_ALERT_TONE_MS < 1000U && APP_CFG_CHIME_TONE_MS <= APP_SOUND_MAX_DURATION_MS,
    "Signals must fit the buzzer and leave a gap between pulses"
);

static ui_alert_settings_t alerts = {
    .hhmm = APP_CFG_ALARM_HHMM,
    .enabled = APP_CFG_ALARM_ENABLED,
    .chime = APP_CFG_CHIME_ENABLED,
};

static struct {
    uint32_t remaining_ms; /*!< Unexpired duration at the last update, zero when idle. */
    uint32_t updated_ms;   /*!< Monotonic reference independent of RTC edits. */
    bool paused;           /*!< Keep the fractional second across pauses. */
    bool visible;          /*!< The countdown owns the display and buttons. */
} timer;

static struct {
    uint32_t started_ms; /*!< Start of the current alert. */
    uint32_t pulse_ms;   /*!< Last audible pulse. */
    uint16_t value;      /*!< Alarm HHMM or 0000 for timer expiry. */
    bool active;         /*!< Suppress other UI actions until dismissal. */
} alert;

static uint32_t save_failed_ms;
static uint8_t save_attempts;
static bool night;
static bool waking;
static uint32_t wake_ms;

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
static uint8_t pending_menu_keys;
static bool transition_frame_present;
static bool menu_frame_present;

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
 * \brief           Apply the saved day preferences before the first illuminated frame
 */
static void prv_restore(void) {
    preferences_t saved;
    app_ui_effect_settings_t effects;
    const nixie_timing_t* timing = &app_display_profile()->timing;
    bool found = bsp_settings_read(&saved, sizeof(saved));

    app_clock_restore_calibration(found ? saved.ppm : APP_CFG_RTC_TRIM_PPM);
    if (!found) {
        return;
    }
    preferences = saved;
    if (saved.options[UI_NIGHT_AUTO] >= 8U) {
        uint16_t packed = saved.options[UI_NIGHT_AUTO];

        alerts.chime = (packed & 2U) != 0U;
        alerts.enabled = (packed & 4U) != 0U;
        alerts.hhmm = (packed >> 3U) - 1U;
    }
    preferences.options[UI_NIGHT_AUTO] &= 1U;
    (void)app_display_set_parameters(saved.brightness_pm, timing->refresh_rate_hz, timing->blanking_time_us);
    effects.effect = saved.transition;
    effects.points = saved.points_dots & ((1U << UI_POINTS_BITS) - 1U);
    effects.dots = saved.points_dots >> UI_POINTS_BITS;
    effects.exercise = saved.exercise_seconds & ((1U << UI_EXERCISE_BITS) - 1U);
    effects.seconds = saved.exercise_seconds >> UI_EXERCISE_BITS;
    effects.seconds = effects.seconds == 0U ? effects.effect : effects.seconds - 1U;
    (void)app_ui_set_effect_settings(&effects);
    (void)app_light_set_effect((ledfx_effect_t)saved.effect);
    (void)app_light_set_colors(saved.primary, saved.secondary);
    (void)app_light_set_speed(saved.speed);
    (void)app_light_set_brightness(saved.brightness);
    (void)app_sound_set_settings(&saved.sound);
}

/**
 * \brief           Queue one write after an accepted change from the UI or console
 */
void app_ui_request_save(void) {
    save_attempts = 2U;
}

/**
 * \brief           Merge confirmed preferences from available modules and write only changed records
 * \return          True if Flash already matches the record or the write succeeded
 */
static bool prv_save_preferences(void) {
    preferences_t previous;
    preferences_t record;
    app_light_status_t light;
    app_display_status_t display;
    app_sound_settings_t sound;
    app_ui_effect_settings_t effects = app_ui_get_effect_settings();

    if (app_display_get_status(&display)) {
        preferences.brightness_pm = display.brightness_pm;
    }
    preferences.ppm = app_clock_get_status().trim_target_ppm;
    preferences.transition = effects.effect;
    preferences.points_dots = effects.points | (effects.dots << UI_POINTS_BITS);
    preferences.exercise_seconds = effects.exercise;
    if (effects.seconds != effects.effect) {
        preferences.exercise_seconds |= (uint8_t)((effects.seconds + 1U) << UI_EXERCISE_BITS);
    }
    if (app_light_get_status(&light)) {
        preferences.effect = (uint8_t)light.effect;
        preferences.primary = light.primary;
        preferences.secondary = light.secondary;
        preferences.speed = light.speed;
        preferences.brightness = light.brightness;
    }
    if (app_sound_get_settings(&sound)) {
        preferences.sound = sound;
    }
    record = preferences;
    if (alerts.chime || alerts.enabled || alerts.hhmm != APP_CFG_ALARM_HHMM) {
        record.options[UI_NIGHT_AUTO] |=
            (alerts.chime ? 2U : 0U) | (alerts.enabled ? 4U : 0U) | ((alerts.hhmm + 1U) << 3U);
    }
    if (bsp_settings_read(&previous, sizeof(previous)) && memcmp(&previous, &record, sizeof(record)) == 0) {
        return true;
    }

    /* Single-bank Flash stalls instruction fetch, including the ADC and scan ISRs. */
    app_hv_pause_for_flash();
    (void)app_display_process(false);
    return bsp_settings_write(&record, sizeof(record));
}

/**
 * \brief           Wait for lighting DMA and allow one delayed retry after a failed Flash write
 * \return          False only when both attempts have failed
 */
bool app_ui_save_pending(void) {
    if (save_attempts == 0U ||
        (save_attempts == 1U && (uint32_t)(bsp_time_ms() - save_failed_ms) < UI_SAVE_RETRY_MS) ||
        bsp_ws2812_is_busy()) {
        return true;
    }
    if (prv_save_preferences()) {
        save_attempts = 0U;
        return true;
    }
    save_failed_ms = bsp_time_ms();
    --save_attempts;
    return save_attempts != 0U;
}

/**
 * \brief           Report the scheduled quiet interval, including temporary wake
 * \return          True when application sounds should be suppressed
 */
bool app_ui_is_night(void) {
    return night;
}

/**
 * \brief           Apply a half-open local time interval, including across midnight
 * \param[in]       time: Current RTC snapshot
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_schedule(const app_clock_datetime_t* time, uint32_t now) {
    const uint16_t* options = preferences.options;
    uint16_t start = options[UI_NIGHT_START];
    uint16_t end = options[UI_NIGHT_END];
    uint16_t hm = time->hour * 100U + time->minute;
    bool was_night = night;
    bool was_dim = night && !waking;

    night = options[UI_NIGHT_ENABLED] != 0U && (start <= end ? hm >= start && hm < end : hm >= start || hm < end);
    if (night && app_ui_menu_active()) {
        waking = true;
        wake_ms = now;
    } else if (!night || (uint32_t)(now - wake_ms) >= APP_CFG_NIGHT_WAKE_MS) {
        waking = false;
    }
    if (night && !was_night) {
        app_sound_cancel();
    }
    if (was_dim != (night && !waking)) {
        screen = SCREEN_TIME;
        manual = false;
        screen_started_ms = now;
        prv_defer_cathode_exercise(now);
        app_ui_effect_reset();
    }
    app_light_set_limit(night && !waking ? (uint8_t)options[UI_NIGHT_LIGHT] : UINT8_MAX);
}

nixie_status_t app_ui_init(nixie_issue_t* issue) {
    const app_display_profile_t* profile = app_display_profile();
    app_display_status_t display_status;
    app_clock_datetime_t time;
    nixie_status_t result;

    initialized = false;
    view_started = false;
    /* The clock, light and sound can operate even if the display failed. */
    prv_restore();
    screen_started_ms = bsp_time_ms();
    if (app_clock_get(&time)) {
        prv_schedule(&time, screen_started_ms);
    }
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
    app_ui_menu_reset();
    menu_frame_present = false;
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
uint8_t app_ui_numeric_top_point(void) {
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
           layout->points[app_ui_numeric_top_point()] != NIXIE_CHANNEL_UNASSIGNED;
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

/**
 * \brief           Close the menu and resume the regular time screen
 * \param[in]       now: Monotonic time in milliseconds
 */
void app_ui_resume_time(uint32_t now) {
    timer.visible = false;
    wake_ms = now;
    app_ui_menu_reset();
    app_light_set_indicator(NULL);
    fn_state = FN_IDLE;
    pending_menu_keys = 0U;
    screen = SCREEN_TIME;
    manual = false;
    view_started = true;
    screen_started_ms = now;
    last_poll_ms = now - APP_UI_POLL_MS;
}

/**
 * \brief           Start a countdown or return to an existing one without changing its deadline
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \param[in]       seconds: Duration in seconds, zero to show an existing timer
 * \return          Whether a timer is available
 */
bool app_ui_timer_open(uint32_t now, uint16_t seconds) {
    if (seconds != 0U) {
        timer.remaining_ms = (uint32_t)seconds * 1000U;
        timer.updated_ms = now;
        timer.paused = false;
    }
    if (timer.remaining_ms == 0U) {
        return false;
    }
    app_ui_resume_time(now);
    timer.visible = true;
    return true;
}

/**
 * \brief           Account for elapsed time before pausing or polling the countdown
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \return          True once when the countdown expires
 */
static bool prv_timer_expired(uint32_t now) {
    uint32_t elapsed = now - timer.updated_ms;

    if (timer.paused || timer.remaining_ms == 0U) {
        return false;
    }
    timer.updated_ms = now;
    timer.remaining_ms = elapsed < timer.remaining_ms ? timer.remaining_ms - elapsed : 0U;
    return timer.remaining_ms == 0U;
}

/**
 * \brief           Give an alert exclusive control of the display and consume held keys
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \param[in]       value: Alarm time or zero for an expired timer
 */
static void prv_ring(uint32_t now, uint16_t value) {
    app_ui_resume_time(now);
    prv_defer_cathode_exercise(now);
    if (night) {
        waking = false;
        app_light_set_limit((uint8_t)preferences.options[UI_NIGHT_LIGHT]);
    }
    alert.active = true;
    alert.started_ms = now;
    alert.pulse_ms = now - 1000U;
    alert.value = value;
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

    if (!initialized || (unsigned)key >= APP_UI_KEY_COUNT || (unsigned)event > APP_UI_EVENT_LONG_PRESS) {
        return;
    }
    now = bsp_time_ms();
    key_mask = (uint8_t)(1U << key);
    arrow = key == APP_UI_KEY_LEFT || key == APP_UI_KEY_RIGHT;
    if (alert.active) {
        if (event == APP_UI_EVENT_PRESS) {
            alert.active = false;
            app_sound_cancel();
            app_ui_resume_time(now);
        }
        return;
    }
    if (event == APP_UI_EVENT_PRESS) {
        fn_state = FN_IDLE;
        if (night) {
            wake_ms = now;
            if (!waking) {
                waking = true;
                app_light_set_limit(UINT8_MAX);
                if (!timer.visible) {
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
        if (timer.visible) {
            return;
        }
        if (app_ui_menu_active()) {
            app_ui_menu_input(key, event, now);
            if (arrow) {
                return; /* The menu may play a preview at the draft volume. */
            }
        } else if (key == APP_UI_KEY_FN && screen == SCREEN_TIME) {
            fn_state = FN_CLOCK_HELD;
        } else if (arrow) {
            prv_step_screen(key == APP_UI_KEY_RIGHT ? 1 : -1);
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
    if (timer.visible) {
        pending_menu_keys &= (uint8_t)~key_mask;
        if (prv_timer_expired(now)) {
            prv_ring(now, 0U);
        } else if (key == APP_UI_KEY_FN || event == APP_UI_EVENT_LONG_PRESS) {
            if (key == APP_UI_KEY_OK) {
                timer.remaining_ms = 0U;
            }
            app_ui_resume_time(now);
        } else {
            timer.updated_ms = now;
            timer.paused = !timer.paused;
        }
        return;
    }
    if (event == APP_UI_EVENT_LONG_PRESS && !night) {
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
        app_ui_menu_open(now, event == APP_UI_EVENT_LONG_PRESS, preferences.options, &alerts);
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
 * \brief           Fill the minute indicator from left to right
 * \param[in]       second: Current RTC second in `0..59`.
 * \param[in]       mode: Committed or previewed minute indicator.
 * \return          Mask of the internal dots to light on the clock screen.
 */
static uint16_t prv_minute_progress_dots(uint8_t second, uint8_t mode) {
    uint16_t dots = 0U;
    uint8_t remaining;

    if (digit_dot_count == 0U || mode == APP_UI_DOTS_OFF) {
        return 0U;
    }
    remaining = (uint8_t)(1U + ((uint32_t)second * digit_dot_count) / APP_UI_SECONDS_PER_MINUTE);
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
bool app_ui_put_unsigned(uint8_t* symbols, uint32_t value, uint8_t end) {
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
        uint8_t bottom = app_ui_numeric_top_point() + 1U;
        bool internal;

        tube = board->elements[dot_element].tube;
        internal = tube->dot_before_digit && (digit_dot_elements & (1U << dot_element)) != 0U;
        if (!internal) {
            dot_element = layout->digits[integer_end - 1U];
            tube = board->elements[dot_element].tube;
            internal = !tube->dot_before_digit && (digit_dot_elements & (1U << dot_element)) != 0U;
        }
        if ((internal || layout->points[bottom] != NIXIE_CHANNEL_UNASSIGNED) &&
            app_ui_put_unsigned(symbols, value / 10U, integer_end)) {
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
    if (!fractional && !app_ui_put_unsigned(symbols, value, end)) {
        return false;
    }
    if (negative && value != 0U) {
        app_ui_set_point(symbols, app_ui_numeric_top_point());
    }
    return true;
}

/**
 * \brief           Publish the frame and synchronize LEDs only to accepted digit content
 * \param[in]       frame: Candidate including both pulses of a crossfade
 * \return          Display publication status
 */
nixie_status_t app_ui_publish(const app_display_frame_t* frame) {
    nixie_status_t status = app_display_present(frame);
    uint16_t visible = 0U;

    if (status == NIXIE_OK) {
        for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
            uint8_t element = layout->digits[idx];

            if ((frame->blend < UINT8_MAX && frame->symbols[element] < NIXIE_DIGIT_COUNT) ||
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
 * \return          True when the display accepted the frame
 */
bool app_ui_present_view(const app_display_frame_t* frame) {
    nixie_status_t result = app_ui_publish(frame);

    if (result == NIXIE_OK || result == NIXIE_NOT_READY) {
        cathode_exercise.frame_present = false;
        transition_frame_present = false;
        menu_frame_present = result == NIXIE_OK && frame->use_profile_output;
    }
    return result == NIXIE_OK;
}

/**
 * \brief           Erase temporary content when the regular view is unavailable
 */
static void prv_clear_temporary_frame(void) {
    if (cathode_exercise.frame_present || transition_frame_present || menu_frame_present) {
        app_display_frame_t frame = {.element_count = board->element_count};

        memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
        if (app_ui_present_view(&frame)) {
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
        timer.visible ||
        alert.active ||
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
    };

    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (exercise) {
        uint8_t symbols = NIXIE_DIGIT_COUNT + (digit_dot_count != 0U);
        uint8_t count = draft->exercise == APP_UI_EXERCISE_ALL ? symbols : symbols * layout->digit_count;

        prv_exercise_frame(&frame, draft->exercise, (elapsed / APP_CFG_EXERCISE_STEP_MS) % count, symbols);
        (void)app_ui_present_view(&frame);
        return;
    }
    frame.blink_elements = prv_render_time(frame.symbols, &sample, true);
    frame.dot_elements = prv_minute_progress_dots((elapsed / 50U) % APP_UI_SECONDS_PER_MINUTE, draft->dots);
    if (app_ui_effect_present(&frame, SCREEN_TIME, elapsed, draft, &transition_frame_present) == NIXIE_OK) {
        menu_frame_present = true;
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
    uint8_t mode = step != 0U ? cathode_exercise.mode : app_ui_get_effect_settings().exercise;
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

    frame = (app_display_frame_t){.element_count = board->element_count};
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
    menu_frame_present = false;
    return true;
}

/**
 * \brief           Observe calendar minute changes independently of the visible screen
 * \param[in]       time: Valid local date and time
 * \param[in]       now: Monotonic timestamp in milliseconds
 */
static void prv_minute_events(const app_clock_datetime_t* time, uint32_t now) {
    static uint16_t previous = UINT16_MAX;
    static uint32_t last_alarm;
    static uint32_t last_chime;
    uint16_t hhmm = time->hour * 100U + time->minute;
    uint16_t before = previous;
    uint32_t date;
    uint32_t stamp;

    if (hhmm == previous) {
        return;
    }
    previous = hhmm;
    if (before == UINT16_MAX) {
        return; /* No replay on boot in the middle of a minute. */
    }
    date = ((uint32_t)time->year * 13U + time->month) * 32U + time->day;
    stamp = (date << 12U) | hhmm;
    if (alerts.enabled && hhmm == alerts.hhmm && last_alarm != stamp) {
        last_alarm = stamp;
        prv_ring(now, hhmm);
    }
    if (time->minute == 0U &&
        time->second == 0U &&
        before % 100U == 59U &&
        (before / 100U + 1U) % 24U == time->hour &&
        last_chime != stamp) {
        last_chime = stamp;
        if (alerts.chime && !night && !alert.active) {
            (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_CHIME_TONE_MS);
        }
    }
}

/**
 * \brief           Generate short audible pulses and a flashing four-digit notification
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \param[in]       can_render: Whether the display is available
 */
static void prv_show_countdown_or_alert(uint32_t now, bool can_render) {
    app_display_frame_t frame = {.element_count = board->element_count};
    app_display_status_t display;
    uint16_t seconds = (timer.remaining_ms + 999U) / 1000U;
    uint16_t value = alert.active ? alert.value : (seconds / 60U) * 100U + seconds % 60U;
    uint16_t limit = night && !waking ? preferences.options[UI_NIGHT_DISPLAY] : NIXIE_BRIGHTNESS_MAX;

    if (alert.active && !night && now - alert.pulse_ms >= 1000U) {
        alert.pulse_ms = now;
        (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_ALERT_TONE_MS);
    }
    if (!can_render) {
        return;
    }
    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (!alert.active || (now - alert.started_ms) % 1000U < 500U) {
        app_ui_put_pair(frame.symbols, 0U, value / 100U);
        app_ui_put_pair(frame.symbols, APP_UI_DIGITS_PER_PAIR, value % 100U);
        app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
        if (alert.active || !timer.paused) {
            app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_TOP);
        }
    }
    /* Respect the working brightness except when an alert would be invisible. */
    if (alert.active && (limit == 0U || (app_display_get_status(&display) && display.brightness_pm == 0U))) {
        frame.use_profile_output = true;
        limit = APP_CFG_ALERT_DARK_PM;
    }
    frame.dimming_pm = NIXIE_BRIGHTNESS_MAX - limit;
    (void)app_ui_present_view(&frame);
}

/**
 * \brief           Poll the clock and countdown even while the menu or an alert owns the display
 * \param[in]       now: Monotonic timestamp in milliseconds
 * \param[in]       can_render: Whether the display is available
 */
static void prv_update_view(uint32_t now, bool can_render) {
    app_clock_datetime_t datetime;
    app_bme280_readings_t readings;
    const app_bme280_readings_t* sample;
    const ledfx_rgb_t* indicator = NULL;
    const uint16_t* options = preferences.options;
    app_display_frame_t frame = {.element_count = board->element_count};
    uint32_t duration;
    bool time_valid = false;
    bool snapshot = prv_read_clock(&datetime, &time_valid);
    bool date_valid = snapshot && time_valid && app_clock_datetime_is_valid(&datetime);
    bool automatic;
    bool formatted = true;

    if (snapshot && time_valid) {
        prv_schedule(&datetime, now);
    }
    if (prv_timer_expired(now)) {
        prv_ring(now, 0U);
    }
    if (date_valid) {
        prv_minute_events(&datetime, now);
    }
    if (alert.active && now - alert.started_ms >= APP_CFG_ALERT_DURATION_MS) {
        alert.active = false;
        app_sound_cancel();
        app_ui_resume_time(now);
    }
    if (alert.active || timer.visible) {
        prv_show_countdown_or_alert(now, can_render);
        return;
    }
    if (app_ui_menu_active() || !view_started) {
        return;
    }
    if (!snapshot) {
        if (can_render) {
            if (transition_frame_present) {
                app_ui_effect_reset();
            }
            prv_clear_temporary_frame();
        }
        return;
    }
    if (can_render && !night && prv_run_cathode_exercise(now)) {
        return;
    }
    sample = app_bme280_get(&readings) ? &readings : NULL;
    automatic = options[SCREEN_TIME] != 0U && (!night || (!waking && options[UI_NIGHT_AUTO] != 0U));
    duration = manual ? APP_CFG_MANUAL_SCREEN_MS : (uint32_t)options[screen] * 1000U;
    if (((pending_menu_keys & (1U << APP_UI_KEY_FN)) == 0U &&
         (manual || automatic) &&
         (uint32_t)(now - screen_started_ms) >= duration) ||
        (!manual && !automatic && screen != SCREEN_TIME) ||
        !prv_screen_available(screen, date_valid, sample)) {
        if (manual || !automatic) {
            screen = SCREEN_TIME;
        } else {
            do {
                screen = (screen_t)((screen + 1U) % SCREEN_COUNT);
            } while (screen != SCREEN_TIME &&
                     (options[screen] == 0U || !prv_screen_available(screen, date_valid, sample)));
        }
        manual = false;
        screen_started_ms = now;
    }
    if (!can_render) {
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
            if (time_valid) {
                frame.dot_elements = prv_minute_progress_dots(datetime.second, app_ui_get_effect_settings().dots);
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
        frame.dimming_pm = NIXIE_BRIGHTNESS_MAX - options[UI_NIGHT_DISPLAY];
        frame.blink_elements = 0U;
        if (screen == SCREEN_TIME) {
            frame.dot_elements = 0U;
        }
        if (app_ui_present_view(&frame)) {
            app_light_set_indicator(indicator);
        }
    } else if (app_ui_effect_present(&frame, formatted ? screen : SCREEN_TIME, now, NULL, &transition_frame_present) ==
               NIXIE_OK) {
        app_light_set_indicator(indicator);
        cathode_exercise.frame_present = false;
        menu_frame_present = false;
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
        prv_update_view(now, can_render);
    }
    if (app_ui_menu_active()) {
        app_ui_menu_process(now, poll, can_render);
    }
}
