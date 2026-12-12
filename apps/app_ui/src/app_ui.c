#include "app_ui.h"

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

/* Each half-cycle must leave room for the ramp and fit app_ui_fade_attenuation(). */
_Static_assert(
    APP_CFG_MENU_SELECT_FADE_MS / 2U > APP_UI_POLL_MS &&
        APP_CFG_MENU_SELECT_FADE_MS <= 8000U &&
        APP_CFG_MENU_ADJUST_FADE_MS / 2U > APP_UI_POLL_MS &&
        APP_CFG_MENU_ADJUST_FADE_MS <= 8000U,
    "Menu fade half-cycles must exceed the dark hold and fit the 4000 ms ramp limit"
);
_Static_assert(
    APP_CFG_EXERCISE_STEP_MS >= APP_UI_CATHODE_POLL_MS && APP_CFG_EXERCISE_INTERVAL_MS > 0U,
    "Cathode exercise needs a positive interval and at least one poll per step"
);
_Static_assert(
    APP_CFG_REPEAT_DELAY_MS < APP_CFG_REPEAT_MEDIUM_AFTER_MS &&
        APP_CFG_REPEAT_MEDIUM_AFTER_MS < APP_CFG_REPEAT_FAST_AFTER_MS,
    "Button repeat thresholds must increase"
);
_Static_assert(
    APP_CFG_REPEAT_SLOW_MS >= APP_CFG_REPEAT_MEDIUM_MS &&
        APP_CFG_REPEAT_MEDIUM_MS >= APP_CFG_REPEAT_FAST_MS &&
        APP_CFG_REPEAT_FAST_MS > 0U,
    "Button repeat intervals must stay positive and cannot increase"
);

typedef enum {
    SCREEN_TIME = 0,
    SCREEN_DATE,
    SCREEN_TEMPERATURE,
    SCREEN_HUMIDITY,
    SCREEN_PRESSURE,
    SCREEN_COUNT,
} screen_t;

typedef enum {
    MENU_CLOSED,
    MENU_GROUPS,
    MENU_ITEMS,
    MENU_SELECT_DIGIT,
    MENU_ADJUST_DIGIT,
} menu_level_t;

typedef enum {
    MENU_DISPLAY,
    MENU_LIGHT,
    MENU_TIME,
    MENU_DATE,
    MENU_VOLTAGE,
    MENU_SOUND,
    MENU_AUTO,
    MENU_NIGHT,
    MENU_GROUP_COUNT,
} menu_group_t;

typedef enum {
    SETTING_DISPLAY_BRIGHTNESS,
    SETTING_DISPLAY_EFFECT,
    SETTING_DISPLAY_POINTS,
    SETTING_DISPLAY_EXERCISE,
    SETTING_DISPLAY_REFRESH,
    SETTING_DISPLAY_BLANKING,
    SETTING_LIGHT_BRIGHTNESS,
    SETTING_LIGHT_EFFECT,
    SETTING_LIGHT_PRIMARY,
    SETTING_LIGHT_SECONDARY,
    SETTING_LIGHT_SPEED,
    SETTING_LIGHT_PRIMARY_RED,
    SETTING_LIGHT_PRIMARY_GREEN,
    SETTING_LIGHT_PRIMARY_BLUE,
    SETTING_LIGHT_SECONDARY_RED,
    SETTING_LIGHT_SECONDARY_GREEN,
    SETTING_LIGHT_SECONDARY_BLUE,
    SETTING_VOLTAGE,
    SETTING_SOUND_ENABLED,
    SETTING_SOUND_VOLUME,
    SETTING_AUTO_TIME,
    SETTING_AUTO_DATE,
    SETTING_AUTO_TEMPERATURE,
    SETTING_AUTO_HUMIDITY,
    SETTING_AUTO_PRESSURE,
    SETTING_NIGHT_ENABLED,
    SETTING_NIGHT_START,
    SETTING_NIGHT_END,
    SETTING_NIGHT_DISPLAY,
    SETTING_NIGHT_LIGHT,
    SETTING_NIGHT_AUTO,
    SETTING_COUNT,
} setting_id_t;

typedef enum {
    LIGHT_SETTING_READ,
    LIGHT_SETTING_PREVIEW,
    LIGHT_SETTING_APPLY,
} light_setting_action_t;

typedef struct {
    uint16_t minimum;
    uint16_t maximum;
    uint8_t digits; /* Zero for a choice; LEFT/RIGHT change the whole value. */
} setting_range_t;

static const struct {
    uint8_t first;
    uint8_t count; /* Zero when the group opens directly in its editor. */
} menu_items[MENU_GROUP_COUNT] = {
    [MENU_DISPLAY] = {SETTING_DISPLAY_BRIGHTNESS, SETTING_DISPLAY_BLANKING - SETTING_DISPLAY_BRIGHTNESS + 1U},
    [MENU_LIGHT] = {SETTING_LIGHT_BRIGHTNESS, SETTING_LIGHT_SECONDARY_BLUE - SETTING_LIGHT_BRIGHTNESS + 1U},
    [MENU_VOLTAGE] = {SETTING_VOLTAGE, 0U},
    [MENU_SOUND] = {SETTING_SOUND_ENABLED, SETTING_SOUND_VOLUME - SETTING_SOUND_ENABLED + 1U},
    [MENU_AUTO] = {SETTING_AUTO_TIME, SCREEN_COUNT},
    [MENU_NIGHT] = {SETTING_NIGHT_ENABLED, SETTING_COUNT - SETTING_NIGHT_ENABLED},
};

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

static const setting_range_t setting_ranges[SETTING_COUNT] = {
    [SETTING_DISPLAY_BRIGHTNESS] = {0U, NIXIE_BRIGHTNESS_MAX, 4U},
    [SETTING_DISPLAY_EFFECT] = {0U, APP_UI_EFFECT_COUNT - 1U, 0U},
    [SETTING_DISPLAY_POINTS] = {0U, APP_UI_POINTS_COUNT - 1U, 0U},
    [SETTING_DISPLAY_EXERCISE] = {0U, APP_UI_EXERCISE_COUNT - 1U, 0U},
    [SETTING_DISPLAY_REFRESH] = {APP_DISPLAY_REFRESH_RATE_MIN_HZ, APP_DISPLAY_REFRESH_RATE_MAX_HZ, 3U},
    [SETTING_DISPLAY_BLANKING] = {0U, UINT16_MAX, 5U},
    [SETTING_LIGHT_BRIGHTNESS] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_EFFECT] = {0U, LEDFX_EFFECT_COUNT - 1U, 0U},
    [SETTING_LIGHT_PRIMARY] = {1U, APP_UI_LIGHT_COLOR_COUNT, 0U},
    [SETTING_LIGHT_SECONDARY] = {1U, APP_UI_LIGHT_COLOR_COUNT, 0U},
    [SETTING_LIGHT_SPEED] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_PRIMARY_RED] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_PRIMARY_GREEN] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_PRIMARY_BLUE] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_SECONDARY_RED] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_SECONDARY_GREEN] = {0U, UINT8_MAX, 3U},
    [SETTING_LIGHT_SECONDARY_BLUE] = {0U, UINT8_MAX, 3U},
    [SETTING_VOLTAGE] = {APP_HV_MIN_VOLTAGE_V, APP_HV_MAX_VOLTAGE_V, 3U},
    [SETTING_SOUND_ENABLED] = {0U, 1U, 0U},
    [SETTING_SOUND_VOLUME] = {0U, 100U, 3U},
    [SETTING_AUTO_TIME] = {0U, 9999U, 4U},
    [SETTING_AUTO_DATE] = {0U, 99U, 2U},
    [SETTING_AUTO_TEMPERATURE] = {0U, 99U, 2U},
    [SETTING_AUTO_HUMIDITY] = {0U, 99U, 2U},
    [SETTING_AUTO_PRESSURE] = {0U, 99U, 2U},
    [SETTING_NIGHT_ENABLED] = {0U, 1U, 0U},
    [SETTING_NIGHT_START] = {0U, 2359U, 4U},
    [SETTING_NIGHT_END] = {0U, 2359U, 4U},
    [SETTING_NIGHT_DISPLAY] = {0U, NIXIE_BRIGHTNESS_MAX, 4U},
    [SETTING_NIGHT_LIGHT] = {0U, UINT8_MAX, 3U},
    [SETTING_NIGHT_AUTO] = {0U, 1U, 0U},
};

/* The first five options follow screen_t. Never store temporary brightness limits or previews. */
typedef struct {
    uint16_t options[SETTING_COUNT - SETTING_AUTO_TIME];
    uint16_t brightness_pm;
    int16_t ppm;
    app_ui_effect_settings_t effects;
    app_sound_settings_t sound;
    ledfx_rgb_t primary;
    ledfx_rgb_t secondary;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
} preferences_t;

_Static_assert(sizeof(preferences_t) == 40U, "Settings must have a fixed layout without padding");
_Static_assert(SETTING_NIGHT_ENABLED - SETTING_AUTO_TIME == SCREEN_COUNT, "One duration per screen");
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

static uint16_t options[SETTING_COUNT - SETTING_AUTO_TIME] = {
    [SCREEN_TIME] = APP_CFG_AUTO_TIME_S,
    [SCREEN_DATE] = APP_CFG_AUTO_DATE_S,
    [SCREEN_TEMPERATURE] = APP_CFG_AUTO_TEMPERATURE_S,
    [SCREEN_HUMIDITY] = APP_CFG_AUTO_HUMIDITY_S,
    [SCREEN_PRESSURE] = APP_CFG_AUTO_PRESSURE_S,
    [SETTING_NIGHT_ENABLED - SETTING_AUTO_TIME] = APP_CFG_NIGHT_ENABLED,
    [SETTING_NIGHT_START - SETTING_AUTO_TIME] = APP_CFG_NIGHT_START_HHMM,
    [SETTING_NIGHT_END - SETTING_AUTO_TIME] = APP_CFG_NIGHT_END_HHMM,
    [SETTING_NIGHT_DISPLAY - SETTING_AUTO_TIME] = APP_CFG_NIGHT_DISPLAY_PM,
    [SETTING_NIGHT_LIGHT - SETTING_AUTO_TIME] = APP_CFG_NIGHT_LIGHT_BRIGHTNESS,
    [SETTING_NIGHT_AUTO - SETTING_AUTO_TIME] = APP_CFG_NIGHT_AUTO_ENABLED,
};

static bool save_pending;
static bool night;
static bool waking;
static uint32_t wake_ms;
static bool sync_on_release;

static const uint16_t decimal_places[] = {1U, 10U, 100U, 1000U, 10000U};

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

static struct {
    menu_level_t level;
    menu_group_t group;
    uint32_t activity_ms;
    uint32_t focus_ms;
    uint32_t hold_ms;
    uint32_t last_step_ms;
    uint32_t error_ms;
    uint16_t draft[3]; /* Clock fields in display order, or one scalar. */
    uint8_t item;
    uint8_t cursor;
    int8_t direction;
    bool changed;
    bool seconds_changed;
    bool saving;
    bool error;
    bool frame_present;
} menu;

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
    const nixie_timing_t* timing = &app_display_profile()->timing;
    bool found = bsp_settings_read(&saved, sizeof(saved));

    (void)app_clock_calibrate(found ? saved.ppm : APP_CFG_RTC_TRIM_PPM);
    if (!found) {
        return;
    }
    memcpy(options, saved.options, sizeof(options));
    (void)app_display_set_parameters(saved.brightness_pm, timing->refresh_rate_hz, timing->blanking_time_us);
    (void)app_ui_set_effect_settings(&saved.effects);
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
    save_pending = true;
}

/**
 * \brief           Save committed values when no lighting DMA transfer needs service
 * \return          False on a failed snapshot or Flash write
 */
bool app_ui_save_pending(void) {
    preferences_t saved;
    preferences_t previous;
    app_light_status_t light;
    app_display_status_t display;

    if (!save_pending || bsp_ws2812_is_busy()) {
        return true;
    }
    save_pending = false;
    if (!initialized ||
        !app_display_get_status(&display) ||
        !app_light_get_status(&light) ||
        !app_sound_get_settings(&saved.sound)) {
        return false;
    }
    memcpy(saved.options, options, sizeof(options));
    saved.brightness_pm = display.brightness_pm;
    saved.ppm = app_clock_calibration();
    saved.effects = app_ui_get_effect_settings();
    saved.effect = (uint8_t)light.effect;
    saved.primary = light.primary;
    saved.secondary = light.secondary;
    saved.speed = light.speed;
    saved.brightness = light.brightness;
    if (bsp_settings_read(&previous, sizeof(previous)) && memcmp(&previous, &saved, sizeof(saved)) == 0) {
        return true;
    }

    /* Single-bank Flash stalls instruction fetch, including the ADC and scan ISRs. */
    app_hv_pause_for_flash();
    (void)app_display_process(false);
    return bsp_settings_write(&saved, sizeof(saved));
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
    uint16_t start = options[SETTING_NIGHT_START - SETTING_AUTO_TIME];
    uint16_t end = options[SETTING_NIGHT_END - SETTING_AUTO_TIME];
    uint16_t hm = time->hour * 100U + time->minute;
    bool was_dim = night && !waking;

    night = options[SETTING_NIGHT_ENABLED - SETTING_AUTO_TIME] != 0U &&
            (start <= end ? hm >= start && hm < end : hm >= start || hm < end);
    if (!night || (uint32_t)(now - wake_ms) >= APP_CFG_NIGHT_WAKE_MS) {
        waking = false;
    }
    if (was_dim != (night && !waking)) {
        screen = SCREEN_TIME;
        manual = false;
        screen_started_ms = now;
        prv_defer_cathode_exercise(now);
        app_ui_effect_reset();
    }
    app_light_set_limit(night && !waking ? (uint8_t)options[SETTING_NIGHT_LIGHT - SETTING_AUTO_TIME] : UINT8_MAX);
}

nixie_status_t app_ui_init(nixie_issue_t* issue) {
    const app_display_profile_t* profile = app_display_profile();
    app_display_status_t display_status;
    app_clock_datetime_t time;
    nixie_status_t result;

    initialized = false;
    view_started = false;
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
    memset(&menu, 0, sizeof(menu));
    pending_menu_keys = 0U;
    app_light_set_preview(NULL, 0U);
    screen_started_ms = bsp_time_ms();
    last_poll_ms = screen_started_ms - APP_UI_POLL_MS;
    prv_defer_cathode_exercise(screen_started_ms);
    cathode_exercise.frame_present = false;
    transition_frame_present = false;
    app_ui_effect_reset();
    digit_dot_elements = 0U;
    digit_dot_count = 0U;
    for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
        uint8_t element_idx = layout->digits[idx];

        if ((prv_available_symbols(board->elements[element_idx].tube) & (1U << NIXIE_SYMBOL_DOT)) != 0U) {
            digit_dot_elements |= (uint16_t)(1U << element_idx);
            ++digit_dot_count;
        }
    }
    prv_restore();
    if (app_clock_get(&time)) {
        prv_schedule(&time, screen_started_ms);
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

/**
 * \brief           Close the menu and resume the regular time screen
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_close(uint32_t now) {
    wake_ms = now;
    menu.level = MENU_CLOSED;
    menu.direction = 0;
    menu.saving = false;
    pending_menu_keys = 0U;
    app_light_set_preview(NULL, 0U);
    app_ui_effect_reset();
    screen = SCREEN_TIME;
    manual = false;
    view_started = true;
    screen_started_ms = now;
    last_poll_ms = now - APP_UI_POLL_MS;
}

/**
 * \brief           Identify the scalar setting selected in the current group
 * \return          Setting ID for the current scalar editor
 */
static setting_id_t prv_menu_setting(void) {
    return (setting_id_t)(menu_items[menu.group].first + menu.item);
}

/**
 * \brief           Identify groups edited as RTC fields
 * \return          `true` for the time and date groups.
 */
static bool prv_menu_is_calendar(void) {
    return menu.group == MENU_TIME || menu.group == MENU_DATE;
}

/**
 * \brief           Read, preview or apply the selected lighting setting
 * \param[in]       id: Lighting setting
 * \param[in,out]   value: Value read from the configuration or supplied by the editor
 * \param[in]       action: Operation on the selected setting
 * \return          Whether the lighting operation succeeded
 */
static bool prv_access_light(setting_id_t id, uint16_t* value, light_setting_action_t action) {
    app_light_status_t status;

    if (!app_light_get_status(&status)) {
        return false;
    }
    switch (id) {
        case SETTING_LIGHT_EFFECT:
            if (action == LIGHT_SETTING_READ) {
                *value = (uint16_t)status.effect;
                return true;
            }
            status.effect = (ledfx_effect_t)*value;
            if (action == LIGHT_SETTING_APPLY) {
                return app_light_set_effect(status.effect);
            }
            break;
        case SETTING_LIGHT_BRIGHTNESS:
        case SETTING_LIGHT_SPEED: {
            bool speed = id == SETTING_LIGHT_SPEED;
            uint8_t* field = speed ? &status.speed : &status.brightness;

            if (action == LIGHT_SETTING_READ) {
                *value = *field;
                return true;
            }
            *field = (uint8_t)*value;
            if (action == LIGHT_SETTING_APPLY) {
                return speed ? app_light_set_speed(*field) : app_light_set_brightness(*field);
            }
            break;
        }
        default: {
            bool primary =
                id == SETTING_LIGHT_PRIMARY || (id >= SETTING_LIGHT_PRIMARY_RED && id <= SETTING_LIGHT_PRIMARY_BLUE);
            ledfx_rgb_t* color = primary ? &status.primary : &status.secondary;

            if (id == SETTING_LIGHT_PRIMARY || id == SETTING_LIGHT_SECONDARY) {
                if (action == LIGHT_SETTING_READ) {
                    /* Zero represents a custom RGB color outside the preset palette. */
                    *value = 0U;
                    for (size_t idx = 0U; idx < APP_UI_LIGHT_COLOR_COUNT; ++idx) {
                        const ledfx_rgb_t* preset = &light_palette[idx];

                        if (preset->r == color->r && preset->g == color->g && preset->b == color->b) {
                            *value = (uint16_t)(idx + 1U);
                            break;
                        }
                    }
                    return true;
                }
                if (*value != 0U) {
                    *color = light_palette[*value - 1U];
                }
            } else {
                setting_id_t first = primary ? SETTING_LIGHT_PRIMARY_RED : SETTING_LIGHT_SECONDARY_RED;
                uint8_t* channels[] = {&color->r, &color->g, &color->b};
                uint8_t* channel = channels[id - first];

                if (action == LIGHT_SETTING_READ) {
                    *value = *channel;
                    return true;
                }
                *channel = (uint8_t)*value;
            }
            if (action == LIGHT_SETTING_APPLY) {
                return app_light_set_colors(status.primary, status.secondary);
            }
            status.effect = LEDFX_EFFECT_STATIC;
            status.primary = *color;
            break;
        }
    }
    app_light_set_preview(&status, 0U);
    return true;
}

/**
 * \brief           Edit one half of the RTC calendar while preserving the other half
 * \param[in]       write: True to commit, false to initialize the draft
 * \return          Whether the calendar could be read or written
 */
static nixie_status_t prv_menu_clock_access(bool write) {
    app_clock_datetime_t datetime;
    uint8_t days;

    if (!app_clock_get(&datetime)) {
        return NIXIE_NOT_READY;
    }
    days = app_clock_days_in_month(datetime.year, datetime.month);
    if (datetime.day == 0U || datetime.day > days) {
        datetime.year = APP_CLOCK_YEAR_MIN;
        datetime.month = 1U;
        datetime.day = 1U;
        menu.changed = true;
    }
    if (datetime.hour > 23U || datetime.minute > 59U || datetime.second > 59U) {
        datetime.hour = 0U;
        datetime.minute = 0U;
        datetime.second = 0U;
        menu.changed = true;
    }
    if (menu.group == MENU_TIME) {
        if (write) {
            datetime.hour = (uint8_t)menu.draft[0];
            datetime.minute = (uint8_t)menu.draft[1];
            if (menu.seconds_changed) {
                datetime.second = (uint8_t)menu.draft[2];
            }
        } else {
            menu.draft[0] = datetime.hour;
            menu.draft[1] = datetime.minute;
            menu.draft[2] = datetime.second;
        }
    } else if (write) {
        datetime.day = (uint8_t)menu.draft[0];
        datetime.month = (uint8_t)menu.draft[1];
        datetime.year = (uint16_t)(APP_CLOCK_YEAR_MIN + menu.draft[2]);
    } else {
        menu.draft[0] = datetime.day;
        menu.draft[1] = datetime.month;
        menu.draft[2] = (uint16_t)(datetime.year - APP_CLOCK_YEAR_MIN);
    }
    return !write || app_clock_set(&datetime) == APP_CLOCK_SET_OK ? NIXIE_OK : NIXIE_NOT_READY;
}

/**
 * \brief           Read or commit the current draft using the owning application
 * \param[in]       write: True to commit, false to initialize the draft
 * \return          Result, including a retryable display publication
 */
static nixie_status_t prv_menu_access(bool write) {
    uint16_t* value = &menu.draft[0];
    setting_id_t id = prv_menu_setting();

    if (prv_menu_is_calendar()) {
        return prv_menu_clock_access(write);
    }
    if (id >= SETTING_AUTO_TIME) {
        uint16_t* option = &options[id - SETTING_AUTO_TIME];

        if (!write) {
            *value = *option;
        } else if ((id == SETTING_NIGHT_START || id == SETTING_NIGHT_END) && *value % 100U >= 60U) {
            return NIXIE_INVALID_ARGUMENT;
        } else {
            *option = *value;
        }
        return NIXIE_OK;
    }
    if (menu.group == MENU_LIGHT) {
        return prv_access_light(id, value, write ? LIGHT_SETTING_APPLY : LIGHT_SETTING_READ)
                   ? NIXIE_OK
                   : NIXIE_NOT_READY;
    }
    if (menu.group == MENU_SOUND) {
        app_sound_settings_t settings;

        if (!app_sound_get_settings(&settings)) {
            return NIXIE_NOT_READY;
        }
        if (write) {
            if (id == SETTING_SOUND_ENABLED) {
                settings.enabled = *value != 0U;
            } else {
                settings.volume_percent = (uint8_t)*value;
            }
            return app_sound_set_settings(&settings) ? NIXIE_OK : NIXIE_NOT_READY;
        }
        *value = id == SETTING_SOUND_ENABLED ? (uint16_t)settings.enabled : settings.volume_percent;
        return NIXIE_OK;
    }
    if (menu.group == MENU_VOLTAGE) {
        if (write) {
            return app_hv_set_voltage(*value) ? NIXIE_OK : NIXIE_NOT_READY;
        }
        app_hv_status_t status;

        if (!app_hv_get_status(&status)) {
            return NIXIE_NOT_READY;
        }
        *value = status.target_v;
        return NIXIE_OK;
    }
    if (id == SETTING_DISPLAY_BRIGHTNESS || id == SETTING_DISPLAY_REFRESH || id == SETTING_DISPLAY_BLANKING) {
        app_display_status_t status;
        uint16_t* field;

        if (!app_display_get_status(&status)) {
            return NIXIE_NOT_READY;
        }
        field = id == SETTING_DISPLAY_BRIGHTNESS
                    ? &status.brightness_pm
                    : (id == SETTING_DISPLAY_REFRESH ? &status.refresh_rate_hz : &status.blanking_time_us);
        if (write) {
            *field = *value;
            return app_display_set_parameters(status.brightness_pm, status.refresh_rate_hz, status.blanking_time_us);
        }
        *value = *field;
        return NIXIE_OK;
    }

    app_ui_effect_settings_t effects = app_ui_get_effect_settings();
    uint8_t* field = id == SETTING_DISPLAY_EFFECT
                         ? &effects.effect
                         : (id == SETTING_DISPLAY_POINTS ? &effects.points : &effects.exercise);

    if (write) {
        *field = (uint8_t)*value;
        return app_ui_set_effect_settings(&effects) ? NIXIE_OK : NIXIE_INVALID_ARGUMENT;
    }
    *value = *field;
    return NIXIE_OK;
}

/**
 * \brief           Get the number of selectable digits for the current editor
 * \return          Six clock digits, the scalar width, or one choice cursor
 */
static uint8_t prv_menu_cursor_count(void) {
    if (prv_menu_is_calendar()) {
        return APP_UI_TIME_HMS_DIGITS;
    }
    uint8_t digits = setting_ranges[prv_menu_setting()].digits;

    return digits == 0U ? 1U : digits;
}

/**
 * \brief           Step within a cyclic range, including an initially unlisted choice
 * \param[in]       value: Current digit or choice
 * \param[in]       minimum: First value in the range
 * \param[in]       maximum: Last value in the range
 * \param[in]       direction: Positive to increment, negative to decrement
 * \return          Adjacent permitted value
 */
static uint16_t prv_step_choice(uint16_t value, uint16_t minimum, uint16_t maximum, int8_t direction) {
    if (direction > 0) {
        return value >= minimum && value < maximum ? (uint16_t)(value + 1U) : minimum;
    }
    return value > minimum && value <= maximum ? (uint16_t)(value - 1U) : maximum;
}

/**
 * \brief           Move menu focus or adjust one draft digit or choice
 * \param[in]       direction: Positive for RIGHT, negative for LEFT
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_step(int8_t direction, uint32_t now) {
    setting_range_t range;
    uint16_t* value = &menu.draft[0];
    uint16_t next;
    uint8_t digit_pos = menu.cursor;
    bool calendar;

    if (menu.saving) {
        return;
    }
    if (menu.level == MENU_GROUPS) {
        menu.group = (menu_group_t)prv_step_choice(menu.group, 0U, MENU_GROUP_COUNT - 1U, direction);
        menu.focus_ms = now;
        return;
    }
    if (menu.level == MENU_ITEMS) {
        menu.item = (uint8_t)prv_step_choice(menu.item, 0U, menu_items[menu.group].count - 1U, direction);
        menu.focus_ms = now;
        return;
    }
    if (menu.level == MENU_SELECT_DIGIT) {
        uint8_t cursor = (uint8_t)prv_step_choice(menu.cursor, 0U, prv_menu_cursor_count() - 1U, direction);

        if (cursor != menu.cursor) {
            menu.cursor = cursor;
            menu.focus_ms = now;
        }
        return;
    }
    calendar = prv_menu_is_calendar();
    if (calendar) {
        uint8_t field = digit_pos / APP_UI_DIGITS_PER_PAIR;

        digit_pos %= APP_UI_DIGITS_PER_PAIR;
        value = &menu.draft[field];
        if (menu.group == MENU_TIME) {
            range = (setting_range_t){0U, field == 0U ? 23U : 59U, APP_UI_DIGITS_PER_PAIR};
        } else {
            uint16_t maximum = APP_CLOCK_YEAR_MAX - APP_CLOCK_YEAR_MIN;

            if (field == 0U) {
                maximum =
                    app_clock_days_in_month((uint16_t)(APP_CLOCK_YEAR_MIN + menu.draft[2]), (uint8_t)menu.draft[1]);
            } else if (field == 1U) {
                maximum = 12U;
            }
            range = (setting_range_t){field == 2U ? 0U : 1U, maximum, APP_UI_DIGITS_PER_PAIR};
        }
    } else {
        range = setting_ranges[prv_menu_setting()];
    }

    if (range.digits == 0U) {
        next = prv_step_choice(*value, range.minimum, range.maximum, direction);
    } else {
        uint32_t place = decimal_places[range.digits - digit_pos - 1U];

        if (!calendar) {
            int32_t step = (int32_t)place;
            int32_t candidate = (int32_t)*value + (direction > 0 ? step : -step);

            if (candidate < range.minimum) {
                candidate = range.minimum;
            } else if (candidate > range.maximum) {
                candidate = range.maximum;
            }
            next = (uint16_t)candidate;
        } else {
            uint32_t digit = ((uint32_t)*value / place) % 10U;
            uint32_t base = *value - digit * place;
            uint32_t maximum = (range.maximum - base) / place;
            uint32_t minimum = range.minimum > base ? (range.minimum - base + place - 1U) / place : 0U;

            if (maximum >= NIXIE_DIGIT_COUNT) {
                maximum = NIXIE_DIGIT_COUNT - 1U;
            }
            next =
                (uint16_t)(base +
                           place * prv_step_choice((uint16_t)digit, (uint16_t)minimum, (uint16_t)maximum, direction));
        }
    }
    if (next != *value) {
        *value = next;
        menu.changed = true;
        if (menu.group == MENU_TIME && value == &menu.draft[2]) {
            menu.seconds_changed = true;
        }
        if (menu.group == MENU_LIGHT) {
            (void)prv_access_light(prv_menu_setting(), value, LIGHT_SETTING_PREVIEW);
        } else if (menu.group == MENU_DATE && value != &menu.draft[0]) {
            uint8_t days =
                app_clock_days_in_month((uint16_t)(APP_CLOCK_YEAR_MIN + menu.draft[2]), (uint8_t)menu.draft[1]);

            if (menu.draft[0] > days) {
                menu.draft[0] = days;
            }
        }
    }
}

/**
 * \brief           Leave the editor and restore the active lighting
 * \param[in]       now: Monotonic time in milliseconds
 * \param[in]       applied: Whether the draft was confirmed
 */
static void prv_menu_leave_editor(uint32_t now, bool applied) {
    menu.level = menu_items[menu.group].count != 0U ? MENU_ITEMS : MENU_GROUPS;
    menu.saving = false;
    menu.direction = 0;
    menu.focus_ms = now;
    app_light_end_preview(applied);
}

/**
 * \brief           Commit the draft, retrying only while publication is busy
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_commit(uint32_t now) {
    nixie_status_t result = menu.changed ? prv_menu_access(true) : NIXIE_OK;

    menu.direction = 0;
    menu.saving = result == NIXIE_BUSY;
    if (result == NIXIE_OK) {
        setting_id_t id = prv_menu_setting();

        if (menu.changed &&
            !prv_menu_is_calendar() &&
            id != SETTING_VOLTAGE &&
            id != SETTING_DISPLAY_REFRESH &&
            id != SETTING_DISPLAY_BLANKING) {
            app_ui_request_save();
        }
        prv_menu_leave_editor(now, menu.changed);
    } else if (result != NIXIE_BUSY) {
        menu.error = true;
        menu.error_ms = now;
    }
}

/**
 * \brief           Open the selected item or toggle adjustment of the focused digit
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_ok(uint32_t now) {
    menu.focus_ms = now;
    if (menu.level == MENU_CLOSED) {
        menu.level = MENU_GROUPS;
        menu.group = MENU_DISPLAY;
        menu.activity_ms = now;
        menu.error = false;
        return;
    }
    if (menu.level == MENU_GROUPS && menu_items[menu.group].count != 0U) {
        menu.level = MENU_ITEMS;
        menu.item = 0U;
        return;
    }
    if (menu.level >= MENU_SELECT_DIGIT) {
        if (!menu.saving) {
            menu.level = menu.level == MENU_SELECT_DIGIT ? MENU_ADJUST_DIGIT : MENU_SELECT_DIGIT;
        }
        return;
    }
    menu.changed = false;
    menu.seconds_changed = false;
    if (menu.level == MENU_GROUPS) {
        menu.item = 0U;
    }
    if (prv_menu_access(false) != NIXIE_OK) {
        menu.error = true;
        menu.error_ms = now;
        return;
    }
    menu.level = MENU_SELECT_DIGIT;
    menu.cursor = 0U;
    if (menu.group == MENU_LIGHT) {
        (void)prv_access_light(prv_menu_setting(), &menu.draft[0], LIGHT_SETTING_PREVIEW);
    }
}

/**
 * \brief           Handle a short Back action at the current level
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_back(uint32_t now) {
    if (menu.level == MENU_ADJUST_DIGIT && !menu.saving) {
        menu.level = MENU_SELECT_DIGIT;
        menu.focus_ms = now;
    } else if (menu.level >= MENU_SELECT_DIGIT) {
        prv_menu_leave_editor(now, false);
    } else if (menu.level == MENU_ITEMS) {
        menu.level = MENU_GROUPS;
        menu.focus_ms = now;
    } else {
        prv_menu_close(now);
    }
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
    if (menu.level != MENU_CLOSED) {
        menu.activity_ms = now;
    }
    if (event == APP_UI_EVENT_PRESS) {
        sync_on_release = false;
        if (night) {
            wake_ms = now;
            if (!waking) {
                waking = true;
                app_light_set_limit(UINT8_MAX);
                prv_menu_close(now);
                return;
            }
        }
        menu.error = false;
        if (transition_frame_present) {
            app_ui_effect_reset();
        }
        if (cathode_exercise.requested || cathode_exercise.next_step != 0U) {
            prv_defer_cathode_exercise(now);
        }
        last_poll_ms = now - APP_UI_POLL_MS;
        if (arrow) {
            int8_t direction = key == APP_UI_KEY_RIGHT ? 1 : -1;

            if (menu.level == MENU_CLOSED) {
                prv_step_screen(direction);
            } else {
                prv_menu_step(direction, now);
                if (menu.level == MENU_ADJUST_DIGIT && !menu.saving) {
                    menu.direction = direction;
                    menu.hold_ms = now;
                    menu.last_step_ms = now;
                }
            }
        } else {
            pending_menu_keys |= key_mask;
            menu.direction = 0;
        }
        if (!night) {
            (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_DURATION_MS);
        }
        return;
    }
    if (event == APP_UI_EVENT_RELEASE) {
        if ((key == APP_UI_KEY_LEFT && menu.direction < 0) || (key == APP_UI_KEY_RIGHT && menu.direction > 0)) {
            menu.direction = 0;
        }
        if ((pending_menu_keys & key_mask) != 0U) {
            pending_menu_keys &= (uint8_t)~key_mask;
            if (key == APP_UI_KEY_OK) {
                prv_menu_ok(now);
            } else {
                if (sync_on_release) {
                    sync_on_release = false;
                    if (!app_clock_round_minute()) {
                        return;
                    }
                }
                prv_menu_back(now);
            }
            last_poll_ms = now - APP_UI_POLL_MS;
        }
        return;
    }
    if (arrow && menu.level >= MENU_SELECT_DIGIT) {
        return;
    }
    if ((pending_menu_keys & key_mask) != 0U) {
        if (key == APP_UI_KEY_OK && menu.level >= MENU_SELECT_DIGIT) {
            pending_menu_keys &= (uint8_t)~key_mask;
            if (!menu.saving) {
                prv_menu_commit(now);
            }
        } else if (key == APP_UI_KEY_FN && menu.level != MENU_CLOSED) {
            pending_menu_keys &= (uint8_t)~key_mask;
            prv_menu_close(now);
        } else if (key == APP_UI_KEY_FN && screen == SCREEN_TIME) {
            sync_on_release = true;
        }
    }
    if (!night) {
        (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_LONG_MS);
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

/**
 * \brief           Fill the minute indicator from left to right
 * \param[in]       second: Current RTC second in `0..59`.
 * \return          Mask of the internal dots to light on the clock screen.
 */
static uint16_t prv_minute_progress_dots(uint8_t second) {
    uint16_t dots = 0U;
    uint8_t remaining;

    if (digit_dot_count == 0U) {
        return 0U;
    }
    remaining = (uint8_t)(1U + ((uint32_t)second * digit_dot_count) / APP_UI_SECONDS_PER_MINUTE);
    for (uint8_t idx = 0U; idx < layout->digit_count && remaining != 0U; ++idx) {
        uint16_t mask = (uint16_t)(1U << layout->digits[idx]);

        if ((digit_dot_elements & mask) != 0U) {
            dots |= mask;
            --remaining;
        }
    }
    return dots;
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
                prv_set_point(symbols, bottom);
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
        prv_set_point(symbols, prv_numeric_top_point());
    }
    return true;
}

/**
 * \brief           Present a settings frame or clear temporary content
 * \param[in]       frame: Logical display content.
 */
static void prv_present_view(const app_display_frame_t* frame) {
    nixie_status_t result = app_display_present(frame);

    if (result == NIXIE_OK || result == NIXIE_NOT_READY) {
        cathode_exercise.frame_present = false;
        transition_frame_present = false;
        menu.frame_present = result == NIXIE_OK && frame->use_profile_output;
    }
}

/**
 * \brief           Erase temporary content when the regular view is unavailable
 */
static void prv_clear_temporary_frame(void) {
    if (cathode_exercise.frame_present || transition_frame_present || menu.frame_present) {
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
    if (!initialized || night || !prv_cathode_exercise_ready()) {
        return NIXIE_NOT_READY;
    }
    if (cathode_exercise.requested ||
        cathode_exercise.frame_present ||
        manual ||
        menu.level != MENU_CLOSED ||
        pending_menu_keys != 0U) {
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
    uint8_t symbols = NIXIE_DIGIT_COUNT + (digit_dot_elements != 0U);
    uint8_t mode = step != 0U ? cathode_exercise.mode : app_ui_get_effect_settings().exercise;
    uint8_t step_count = mode == APP_UI_EXERCISE_ALL ? symbols : symbols * layout->digit_count;
    uint8_t first;
    uint8_t end;
    uint8_t digit;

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
        frame.dot_elements = digit_dot_elements;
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
    menu.frame_present = false;
    return true;
}

/**
 * \brief           Render the current menu level and fade its focused digit
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_show_menu(uint32_t now) {
    app_display_frame_t frame = {.element_count = board->element_count, .use_profile_output = true};
    uint32_t cycle_ms;
    uint32_t half_ms;
    uint32_t phase;
    uint32_t distance_ms;
    uint8_t focus = layout->digit_count - 1U;
    uint8_t anode;

    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (menu.error && (uint32_t)(now - menu.error_ms) < APP_CFG_MENU_ERROR_MS) {
        prv_put_pair(frame.symbols, layout->digit_count - APP_UI_DIGITS_PER_PAIR, 0U);
        if (menu.group != MENU_LIGHT) {
            app_light_set_preview(NULL, 0U);
        }
        prv_present_view(&frame);
        return;
    }
    if (menu.level == MENU_GROUPS) {
        prv_put_pair(frame.symbols, layout->digit_count - APP_UI_DIGITS_PER_PAIR, (uint8_t)(menu.group + 1U));
    } else if (menu.level == MENU_ITEMS) {
        frame.symbols[layout->digits[0]] = (uint8_t)(menu.group + 1U);
        prv_put_pair(frame.symbols, layout->digit_count - APP_UI_DIGITS_PER_PAIR, menu.item + 1U);
        prv_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
    } else if (prv_menu_is_calendar()) {
        uint8_t start = menu.cursor >= layout->digit_count ? 1U : 0U;

        for (uint8_t idx = 0U; idx < layout->digit_count; idx += APP_UI_DIGITS_PER_PAIR) {
            prv_put_pair(frame.symbols, idx, (uint8_t)menu.draft[start + idx / APP_UI_DIGITS_PER_PAIR]);
        }
        prv_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
        if (menu.group == MENU_TIME) {
            prv_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_TOP);
        }
        if (layout->digit_count == APP_UI_TIME_HMS_DIGITS) {
            prv_set_point(frame.symbols, APP_DISPLAY_POINT_RIGHT_BOTTOM);
            if (menu.group == MENU_TIME) {
                prv_set_point(frame.symbols, APP_DISPLAY_POINT_RIGHT_TOP);
            }
        }
        focus = menu.cursor - start * APP_UI_DIGITS_PER_PAIR;
    } else {
        setting_id_t id = prv_menu_setting();
        uint8_t digits = setting_ranges[id].digits;

        if (id == SETTING_NIGHT_START || id == SETTING_NIGHT_END) {
            uint8_t top = prv_numeric_top_point();

            prv_set_point(frame.symbols, top);
            prv_set_point(frame.symbols, top + 1U);
        }

        if (digits == 0U) {
            (void)prv_put_unsigned(frame.symbols, menu.draft[0], layout->digit_count);
        } else {
            uint8_t start = menu.cursor >= layout->digit_count ? digits - layout->digit_count : 0U;
            uint8_t position = digits < layout->digit_count ? layout->digit_count - digits : 0U;

            focus = position + menu.cursor - start;
            for (uint8_t digit = start; digit < digits && position < layout->digit_count; ++digit, ++position) {
                uint16_t place = decimal_places[digits - digit - 1U];

                frame.symbols[layout->digits[position]] = (uint8_t)(menu.draft[0] / place % 10U);
            }
        }
    }
    cycle_ms = menu.level == MENU_ADJUST_DIGIT ? APP_CFG_MENU_ADJUST_FADE_MS : APP_CFG_MENU_SELECT_FADE_MS;
    half_ms = cycle_ms / 2U;
    phase = (uint32_t)(now - menu.focus_ms) % cycle_ms;
    distance_ms = phase < half_ms ? half_ms - phase : phase - half_ms;
    anode = board->elements[layout->digits[focus]].anode_channel;

    frame.attenuation[anode] = app_ui_fade_attenuation(distance_ms, half_ms, APP_UI_POLL_MS);
    if (menu.level >= MENU_SELECT_DIGIT && menu.group != MENU_LIGHT) {
        app_light_set_preview(NULL, layout->digit_led_masks[focus]);
    }
    prv_present_view(&frame);
}

static void prv_update_view(uint32_t now, bool can_render) {
    app_clock_datetime_t datetime;
    app_bme280_readings_t readings;
    const app_bme280_readings_t* sample;
    app_display_frame_t frame = {.element_count = board->element_count};
    uint32_t duration;
    bool time_valid;
    bool date_valid;
    bool automatic;
    bool formatted = true;

    if (!prv_read_clock(&datetime, &time_valid)) {
        if (can_render) {
            if (transition_frame_present) {
                app_ui_effect_reset();
            }
            prv_clear_temporary_frame();
        }
        return;
    }
    if (time_valid) {
        prv_schedule(&datetime, now);
    }
    if (can_render && !night && prv_run_cathode_exercise(now)) {
        return;
    }
    date_valid = time_valid && app_clock_datetime_is_valid(&datetime);
    sample = app_bme280_get(&readings) ? &readings : NULL;
    automatic =
        options[SCREEN_TIME] != 0U && (!night || (!waking && options[SETTING_NIGHT_AUTO - SETTING_AUTO_TIME] != 0U));
    duration = manual ? APP_CFG_MANUAL_SCREEN_MS : (uint32_t)options[screen] * 1000U;
    if (((manual || automatic) && (uint32_t)(now - screen_started_ms) >= duration) ||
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
            if (time_valid) {
                frame.dot_elements = prv_minute_progress_dots(datetime.second);
            }
            break;
    }
    if (!formatted) {
        memset(frame.symbols, NIXIE_SYMBOL_BLANK, board->element_count);
        frame.dot_elements = 0U;
        frame.blink_elements = prv_render_time(frame.symbols, &datetime, time_valid);
    }
    if (night && !waking) {
        frame.dimming_pm = NIXIE_BRIGHTNESS_MAX - options[SETTING_NIGHT_DISPLAY - SETTING_AUTO_TIME];
        frame.blink_elements = 0U;
        if (screen == SCREEN_TIME) {
            frame.dot_elements = 0U;
        }
        prv_present_view(&frame);
    } else if (app_ui_effect_present(&frame, (uint8_t)screen, now, &transition_frame_present) == NIXIE_OK) {
        cathode_exercise.frame_present = false;
        menu.frame_present = false;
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
    if (menu.level != MENU_CLOSED) {
        if (menu.direction != 0) {
            uint32_t held_ms = now - menu.hold_ms;
            uint32_t interval_ms = APP_CFG_REPEAT_SLOW_MS;

            if (held_ms >= APP_CFG_REPEAT_FAST_AFTER_MS) {
                interval_ms = APP_CFG_REPEAT_FAST_MS;
            } else if (held_ms >= APP_CFG_REPEAT_MEDIUM_AFTER_MS) {
                interval_ms = APP_CFG_REPEAT_MEDIUM_MS;
            }
            menu.activity_ms = now;
            if (held_ms >= APP_CFG_REPEAT_DELAY_MS && (uint32_t)(now - menu.last_step_ms) >= interval_ms) {
                prv_menu_step(menu.direction, now);
                menu.last_step_ms = now;
            }
        }
        if ((uint32_t)(now - menu.activity_ms) >= APP_CFG_MENU_TIMEOUT_MS) {
            prv_menu_close(now);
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
    if (menu.level != MENU_CLOSED) {
        if (menu.saving) {
            prv_menu_commit(now);
        }
        if (can_render) {
            prv_show_menu(now);
        } else if (menu.group != MENU_LIGHT) {
            app_light_set_preview(NULL, 0U);
        }
        return;
    }
    prv_update_view(now, can_render);
}
