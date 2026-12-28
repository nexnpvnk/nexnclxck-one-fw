/**
 * \file            app_ui_menu.c
 * \brief           Menu navigation, drafts, previews and commit handling
 */

#include "app_alarm.h"
#include "app_clock.h"
#include "app_config.h"
#include "app_hv.h"
#include "app_light.h"
#include "app_sound.h"
#include "app_ui_effects.h"
#include "app_ui_internal.h"

#include <string.h>

/* Each half-cycle must leave room for the ramp and fit app_ui_fade_attenuation(). */
_Static_assert(
    APP_CFG_MENU_FADE_MS / 2U > APP_UI_POLL_MS && APP_CFG_MENU_FADE_MS <= 8000U,
    "Menu fade half-cycles must exceed the dark hold and fit the 4000 ms ramp limit"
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
_Static_assert(
    APP_CFG_QUICK_STEP_PERCENT > 0U && APP_CFG_QUICK_STEP_PERCENT <= 100U,
    "Quick brightness step must fit the user scale"
);
_Static_assert(
    APP_CFG_MENU_ERROR_MS >= 4U && APP_CFG_EFFECT_PREVIEW_DELAY_MS < APP_CFG_MENU_TIMEOUT_MS,
    "Preview must start before menu timeout"
);

typedef enum {
    MENU_CLOSED,
    MENU_GROUPS,
    MENU_ITEMS,
    MENU_EDIT, /*!< Arrows immediately change the selected field. */
} menu_level_t;

typedef enum {
    MENU_DISPLAY,
    MENU_LIGHT,
    MENU_TIME,
    MENU_DATE,
    MENU_AMBIENT,
    MENU_SOUND,
    MENU_AUTO,
    MENU_NIGHT,
    MENU_TIMER,   /*!< Countdown editor or current countdown. */
    MENU_ALARM,   /*!< Daily alarm. */
    MENU_SERVICE, /*!< Hidden group 99, outside normal navigation. */
    MENU_GROUP_COUNT,
} menu_group_t;

typedef enum {
    SETTING_DISPLAY_BRIGHTNESS,
    SETTING_DISPLAY_EFFECT,
    SETTING_DISPLAY_POINTS,
    SETTING_DISPLAY_EXERCISE,
    SETTING_DISPLAY_DOTS,
    SETTING_DISPLAY_SECONDS,
    SETTING_VOLTAGE,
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
    SETTING_SOUND_ENABLED,
    SETTING_SOUND_VOLUME,
    SETTING_CHIME, /*!< Hourly signal. */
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
    SETTING_AMBIENT_DISPLAY,
    SETTING_AMBIENT_LIGHT,
    SETTING_TIMER,         /*!< Countdown in minutes and seconds. */
    SETTING_ALARM_ENABLED, /*!< Daily alarm switch. */
    SETTING_ALARM_TIME,    /*!< Local alarm time. */
    SETTING_COUNT,
} setting_id_t;

typedef enum {
    LIGHT_SETTING_READ,
    LIGHT_SETTING_PREVIEW,
    LIGHT_SETTING_APPLY,
} light_setting_action_t;

typedef enum {
    EDIT_SWITCH, /*!< Boolean flag. */
    EDIT_CHOICE, /*!< Cyclic list of codes. */
    EDIT_LEVEL,  /*!< Percentage of a native maximum. */
    EDIT_NUMBER, /*!< Bounded scalar value. */
    EDIT_DIGITS, /*!< Select individual decimal places. */
    EDIT_PAIRS,  /*!< Calendar or clock fields. */
} editor_t;

typedef struct {
    uint16_t minimum; /*!< First native value. */
    uint16_t maximum; /*!< Last native value. */
    uint8_t digits;   /*!< Fixed display width, or number of pairs for `EDIT_PAIRS`. */
    uint8_t editor;   /*!< One of the `editor_t` modes. */
} setting_range_t;

_Static_assert(SETTING_NIGHT_ENABLED - SETTING_AUTO_TIME == SCREEN_COUNT, "One duration per screen");
_Static_assert(SETTING_AMBIENT_DISPLAY - SETTING_AUTO_TIME == UI_AMBIENT_DISPLAY, "Ambient options must align");
_Static_assert(SETTING_TIMER - SETTING_AUTO_TIME == UI_OPTION_COUNT, "Menu and stored options must match");
_Static_assert(LEDFX_EFFECT_COUNT <= NIXIE_DIGIT_COUNT, "Each lighting preview code must fit one tube");

static const struct {
    uint8_t first;
    uint8_t count; /* Zero when the group opens directly in its editor. */
} menu_items[MENU_GROUP_COUNT] = {
    [MENU_DISPLAY] = {SETTING_DISPLAY_BRIGHTNESS, SETTING_DISPLAY_SECONDS - SETTING_DISPLAY_BRIGHTNESS + 1U},
    [MENU_LIGHT] = {SETTING_LIGHT_BRIGHTNESS, SETTING_LIGHT_SECONDARY_BLUE - SETTING_LIGHT_BRIGHTNESS + 1U},
    [MENU_AMBIENT] = {SETTING_AMBIENT_DISPLAY, 2U},
    [MENU_SOUND] = {SETTING_SOUND_ENABLED, SETTING_CHIME - SETTING_SOUND_ENABLED + 1U},
    [MENU_AUTO] = {SETTING_AUTO_TIME, SCREEN_COUNT},
    [MENU_NIGHT] = {SETTING_NIGHT_ENABLED, SETTING_AMBIENT_DISPLAY - SETTING_NIGHT_ENABLED},
    [MENU_TIMER] = {SETTING_TIMER, 0U},
    [MENU_ALARM] = {SETTING_ALARM_ENABLED, 2U},
    [MENU_SERVICE] = {SETTING_VOLTAGE, SETTING_DISPLAY_BLANKING - SETTING_VOLTAGE + 1U},
};

static const ledfx_rgb_t light_palette[] = {
    {255U, 80U, 8U},    /*  1: warm orange */
    {255U, 144U, 0U},   /*  2: amber */
    {255U, 208U, 0U},   /*  3: yellow */
    {128U, 255U, 0U},   /*  4: lime */
    {0U, 255U, 0U},     /*  5: green */
    {0U, 255U, 128U},   /*  6: turquoise */
    {0U, 255U, 255U},   /*  7: cyan */
    {0U, 32U, 255U},    /*  8: blue */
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
    [SETTING_DISPLAY_BRIGHTNESS] = {0U, NIXIE_BRIGHTNESS_MAX, 3U, EDIT_LEVEL},
    [SETTING_DISPLAY_EFFECT] = {0U, APP_UI_EFFECT_COUNT - 1U, 0U, EDIT_CHOICE},
    [SETTING_DISPLAY_POINTS] = {0U, APP_UI_POINTS_COUNT - 1U, 0U, EDIT_CHOICE},
    [SETTING_DISPLAY_EXERCISE] = {0U, APP_UI_EXERCISE_COUNT - 1U, 0U, EDIT_CHOICE},
    [SETTING_DISPLAY_DOTS] = {0U, APP_UI_DOTS_COUNT - 1U, 0U, EDIT_CHOICE},
    [SETTING_DISPLAY_SECONDS] = {0U, APP_UI_EFFECT_COUNT - 1U, 0U, EDIT_CHOICE},
    [SETTING_DISPLAY_REFRESH] = {APP_DISPLAY_REFRESH_RATE_MIN_HZ, APP_DISPLAY_REFRESH_RATE_MAX_HZ, 3U, EDIT_DIGITS},
    [SETTING_DISPLAY_BLANKING] = {0U, UINT16_MAX, 5U, EDIT_DIGITS},
    [SETTING_LIGHT_BRIGHTNESS] = {0U, UINT8_MAX, 3U, EDIT_LEVEL},
    [SETTING_LIGHT_EFFECT] = {0U, LEDFX_EFFECT_COUNT - 1U, 0U, EDIT_CHOICE},
    [SETTING_LIGHT_PRIMARY] = {1U, APP_UI_LIGHT_COLOR_COUNT, 0U, EDIT_CHOICE},
    [SETTING_LIGHT_SECONDARY] = {1U, APP_UI_LIGHT_COLOR_COUNT, 0U, EDIT_CHOICE},
    [SETTING_LIGHT_SPEED] = {0U, UINT8_MAX, 3U, EDIT_LEVEL},
    [SETTING_LIGHT_PRIMARY_RED] = {0U, UINT8_MAX, 3U, EDIT_NUMBER},
    [SETTING_LIGHT_PRIMARY_GREEN] = {0U, UINT8_MAX, 3U, EDIT_NUMBER},
    [SETTING_LIGHT_PRIMARY_BLUE] = {0U, UINT8_MAX, 3U, EDIT_NUMBER},
    [SETTING_LIGHT_SECONDARY_RED] = {0U, UINT8_MAX, 3U, EDIT_NUMBER},
    [SETTING_LIGHT_SECONDARY_GREEN] = {0U, UINT8_MAX, 3U, EDIT_NUMBER},
    [SETTING_LIGHT_SECONDARY_BLUE] = {0U, UINT8_MAX, 3U, EDIT_NUMBER},
    [SETTING_VOLTAGE] = {APP_HV_MIN_VOLTAGE_V, APP_HV_MAX_VOLTAGE_V, 3U, EDIT_DIGITS},
    [SETTING_SOUND_ENABLED] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_SOUND_VOLUME] = {0U, 100U, 3U, EDIT_LEVEL},
    [SETTING_AUTO_TIME] = {0U, 9999U, 4U, EDIT_DIGITS},
    [SETTING_AUTO_DATE] = {0U, 99U, 2U, EDIT_NUMBER},
    [SETTING_AUTO_TEMPERATURE] = {0U, 99U, 2U, EDIT_NUMBER},
    [SETTING_AUTO_HUMIDITY] = {0U, 99U, 2U, EDIT_NUMBER},
    [SETTING_AUTO_PRESSURE] = {0U, 99U, 2U, EDIT_NUMBER},
    [SETTING_NIGHT_ENABLED] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_NIGHT_START] = {0U, 23U, 2U, EDIT_PAIRS},
    [SETTING_NIGHT_END] = {0U, 23U, 2U, EDIT_PAIRS},
    [SETTING_NIGHT_DISPLAY] = {0U, NIXIE_BRIGHTNESS_MAX, 3U, EDIT_LEVEL},
    [SETTING_NIGHT_LIGHT] = {0U, UINT8_MAX, 3U, EDIT_LEVEL},
    [SETTING_NIGHT_AUTO] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_AMBIENT_DISPLAY] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_AMBIENT_LIGHT] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_CHIME] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_TIMER] = {0U, 99U, 2U, EDIT_PAIRS},
    [SETTING_ALARM_ENABLED] = {0U, 1U, 0U, EDIT_SWITCH},
    [SETTING_ALARM_TIME] = {0U, 23U, 2U, EDIT_PAIRS},
};

static const uint16_t decimal_places[] = {1U, 10U, 100U, 1000U, 10000U};

static struct {
    menu_level_t level;
    menu_group_t group;
    uint32_t activity_ms;
    uint32_t focus_ms;
    uint32_t hold_ms;
    uint32_t last_step_ms;
    uint32_t error_ms;
    uint16_t draft[3]; /*!< Native value, or pairs in display order. */
    uint16_t initial;  /*!< Preserve exact native values across percentage round trips. */
    uint8_t item;
    uint8_t cursor; /*!< Selected pair or decimal place, starting at units. */
    int8_t direction;
    bool changed;
    uint8_t changed_pairs; /* Bit per edited calendar pair, in display order. */
    uint8_t preferred_day; /* Restore the day when scrolling past a shorter month. */
    bool saving;
    bool error;
    bool quick;
} menu;

/**
 * \brief           Check whether the menu owns the buttons and the display
 * \return          True for all menu levels including quick brightness
 */
bool app_ui_menu_active(void) {
    return menu.level != MENU_CLOSED;
}

/**
 * \brief           Check whether the editor owns OK and FN feedback
 * \return          True while editing a draft, including quick brightness
 */
bool app_ui_menu_editing(void) {
    return menu.level == MENU_EDIT;
}

/** \brief           Discard temporary controls and release the preview outputs */
void app_ui_menu_reset(void) {
    memset(&menu, 0, sizeof(menu));
    app_light_set_preview(NULL, 0U);
    app_ui_effect_reset();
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
        case SETTING_NIGHT_LIGHT:
            if (status.brightness > *value) {
                status.brightness = (uint8_t)*value;
            }
            break;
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
 * \brief           Merge edited pairs into a fresh RTC snapshot, including across midnight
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
            if ((menu.changed_pairs & 1U) != 0U) {
                datetime.hour = (uint8_t)menu.draft[0];
            }
            if ((menu.changed_pairs & 2U) != 0U) {
                datetime.minute = (uint8_t)menu.draft[1];
            }
            if ((menu.changed_pairs & 4U) != 0U) {
                datetime.second = (uint8_t)menu.draft[2];
            }
        } else {
            menu.draft[0] = datetime.hour;
            menu.draft[1] = datetime.minute;
            menu.draft[2] = datetime.second;
        }
    } else if (write) {
        if ((menu.changed_pairs & 2U) != 0U) {
            datetime.month = (uint8_t)menu.draft[1];
        }
        if ((menu.changed_pairs & 4U) != 0U) {
            datetime.year = (uint16_t)(APP_CLOCK_YEAR_MIN + menu.draft[2]);
        }
        days = app_clock_days_in_month(datetime.year, datetime.month);
        if ((menu.changed_pairs & 1U) != 0U) {
            datetime.day = (uint8_t)menu.draft[0];
        } else if (datetime.day > days) {
            /* An unedited day follows the RTC, limited by the new month. */
            datetime.day = days;
        }
    } else {
        menu.preferred_day = datetime.day;
        menu.draft[0] = datetime.day;
        menu.draft[1] = datetime.month;
        menu.draft[2] = (uint16_t)(datetime.year - APP_CLOCK_YEAR_MIN);
    }
    return !write || app_clock_set(&datetime) == APP_CLOCK_SET_OK ? NIXIE_OK : NIXIE_NOT_READY;
}

/**
 * \brief           Select a field in a local effects snapshot for editing or preview
 * \param[in,out]   effects: Copy of the committed effects
 * \return          Address of the active display choice, or NULL for other settings
 */
static uint8_t* prv_effect_field(app_ui_effect_settings_t* effects) {
    switch (prv_menu_setting()) {
        case SETTING_DISPLAY_POINTS:
            return &effects->points;
        case SETTING_DISPLAY_EXERCISE:
            return &effects->exercise;
        case SETTING_DISPLAY_DOTS:
            return &effects->dots;
        case SETTING_DISPLAY_SECONDS:
            return &effects->seconds;
        case SETTING_DISPLAY_EFFECT:
            return &effects->effect;
        default:
            return NULL;
    }
}

/**
 * \brief           Read or commit the current draft using the owning application
 * \param[in]       write: True to commit, false to initialize the draft
 * \return          Result, including a retryable display publication
 */
static nixie_status_t prv_menu_access(bool write) {
    app_ui_effect_settings_t effects;
    setting_id_t id = prv_menu_setting();
    uint16_t* value = &menu.draft[0];
    uint8_t* effect_field;
    app_schedule_t* schedule = app_settings_schedule();
    uint16_t* option = NULL;

    if (prv_menu_is_calendar()) {
        return prv_menu_clock_access(write);
    }
    if (id == SETTING_CHIME || id == SETTING_ALARM_ENABLED) {
        bool* flag = id == SETTING_CHIME ? &schedule->alerts.chime : &schedule->alerts.enabled;

        if (write) {
            *flag = *value != 0U;
        } else {
            *value = *flag;
        }
        return NIXIE_OK;
    }
    if (id == SETTING_TIMER) {
        menu.draft[0] = 0U;
        menu.draft[1] = 0U;
        return NIXIE_OK;
    }
    if (id == SETTING_ALARM_TIME) {
        option = &schedule->alerts.hhmm;
    } else if (id >= SETTING_AUTO_TIME && id < SETTING_TIMER) {
        option = &schedule->options[id - SETTING_AUTO_TIME];
    }
    if (option != NULL) {
        if (setting_ranges[id].editor == EDIT_PAIRS) {
            if (write) {
                *option = menu.draft[0] * 100U + menu.draft[1];
            } else {
                menu.draft[0] = *option / 100U;
                menu.draft[1] = *option % 100U;
            }
        } else if (write) {
            *option = *value;
        } else {
            *value = *option;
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
    if (id == SETTING_VOLTAGE) {
        app_hv_status_t status;

        if (write) {
            return app_hv_set_voltage(*value) ? NIXIE_OK : NIXIE_NOT_READY;
        }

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

    effects = *app_settings_effects();
    effect_field = prv_effect_field(&effects);
    if (effect_field == NULL) {
        return NIXIE_INVALID_ARGUMENT;
    }

    if (write) {
        *effect_field = (uint8_t)*value;
        return app_ui_set_effect_settings(&effects) ? NIXIE_OK : NIXIE_INVALID_ARGUMENT;
    }
    *value = *effect_field;
    return NIXIE_OK;
}

/**
 * \brief           Select the same pair editor for both calendar groups
 * \return          Current editor descriptor
 */
static const setting_range_t* prv_editor(void) {
    static const setting_range_t calendar = {0U, 23U, 3U, EDIT_PAIRS};

    return prv_menu_is_calendar() ? &calendar : &setting_ranges[prv_menu_setting()];
}

/**
 * \brief           Count editable fields, starting at units for long decimal values
 * \return          One for scalar editors, otherwise the field count
 */
static uint8_t prv_menu_cursor_count(void) {
    const setting_range_t* range = prv_editor();

    return range->editor == EDIT_PAIRS || range->editor == EDIT_DIGITS ? range->digits : 1U;
}

/**
 * \brief           Round a native level to the percentage displayed on the tubes
 * \param[in]       value: Native value
 * \param[in]       maximum: Native full-scale level
 * \return          Nearest percentage
 */
static uint16_t prv_percent(uint16_t value, uint16_t maximum) {
    uint16_t percent = ((uint32_t)value * 100U + maximum / 2U) / maximum;

    /* Keep the endpoints exclusive to actual off and full scale. */
    if (percent == 0U && value != 0U) {
        return 1U;
    }
    return percent == 100U && value < maximum ? 99U : percent;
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
 * \brief           Skip choices that cannot be displayed on this panel
 * \return          True if the current item has a physical output
 */
static bool prv_item_available(void) {
    switch (prv_menu_setting()) {
        case SETTING_DISPLAY_SECONDS:
            return app_display_profile()->layout->digit_count == APP_UI_TIME_HMS_DIGITS;
        case SETTING_DISPLAY_DOTS:
            return app_ui_has_dots();
        default:
            return true;
    }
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
    uint8_t field = menu.cursor;

    if (menu.saving) {
        return;
    }
    if (menu.level == MENU_GROUPS) {
        menu.group = (menu_group_t)prv_step_choice(menu.group, 0U, MENU_SERVICE - 1U, direction);
        menu.focus_ms = now;
        return;
    }
    if (menu.level == MENU_ITEMS) {
        do {
            menu.item = (uint8_t)prv_step_choice(menu.item, 0U, menu_items[menu.group].count - 1U, direction);
        } while (!prv_item_available());
        menu.focus_ms = now;
        return;
    }
    range = *prv_editor();
    if (range.editor == EDIT_PAIRS) {
        value = &menu.draft[field];
        if (field != 0U) {
            range.maximum = 59U;
        }
        if (menu.group == MENU_DATE) {
            range.minimum = field == 2U ? 0U : 1U;
            range.maximum = APP_CLOCK_YEAR_MAX - APP_CLOCK_YEAR_MIN;
            if (field == 0U) {
                range.maximum =
                    app_clock_days_in_month((uint16_t)(APP_CLOCK_YEAR_MIN + menu.draft[2]), (uint8_t)menu.draft[1]);
            } else if (field == 1U) {
                range.maximum = 12U;
            }
        }
    }

    if (range.editor == EDIT_LEVEL || range.editor == EDIT_NUMBER || range.editor == EDIT_DIGITS) {
        bool level = range.editor == EDIT_LEVEL;
        int32_t maximum = level ? 100 : range.maximum;
        int32_t step = menu.quick ? APP_CFG_QUICK_STEP_PERCENT : decimal_places[field];
        int32_t candidate = level ? prv_percent(*value, range.maximum) : *value;

        candidate += direction > 0 ? step : -step;
        if (candidate < range.minimum) {
            candidate = range.minimum;
        } else if (candidate > maximum) {
            candidate = maximum;
        }
        next = (uint16_t)candidate;
        if (level && next == prv_percent(menu.initial, range.maximum)) {
            next = menu.initial;
        } else if (level) {
            next = ((uint32_t)next * range.maximum + 50U) / 100U;
        }
    } else {
        next = prv_step_choice(*value, range.minimum, range.maximum, direction);
    }
    if (next != *value) {
        menu.focus_ms = now;
        app_ui_effect_reset();
        *value = next;
        menu.changed = range.editor != EDIT_LEVEL || next != menu.initial;
        if (prv_menu_is_calendar()) {
            menu.changed_pairs |= (uint8_t)(1U << field);
        }
        if (menu.group == MENU_LIGHT || prv_menu_setting() == SETTING_NIGHT_LIGHT) {
            (void)prv_access_light(prv_menu_setting(), value, LIGHT_SETTING_PREVIEW);
        } else if (menu.group == MENU_DATE) {
            uint8_t days =
                app_clock_days_in_month((uint16_t)(APP_CLOCK_YEAR_MIN + menu.draft[2]), (uint8_t)menu.draft[1]);

            if (field == 0U) {
                menu.preferred_day = (uint8_t)next;
            }
            menu.draft[0] = menu.preferred_day > days ? days : menu.preferred_day;
        }
    }
}

/**
 * \brief           Leave the editor and restore the active lighting
 * \param[in]       now: Monotonic time in milliseconds
 * \param[in]       applied: Whether the draft was confirmed
 */
static void prv_menu_leave_editor(uint32_t now, bool applied) {
    if (menu.quick) {
        app_ui_resume_time(now);
        return;
    }
    app_ui_effect_reset();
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
    nixie_status_t result;
    app_display_status_t display;

    if (menu.group == MENU_SERVICE && (!app_display_get_status(&display) || !display.running)) {
        result = NIXIE_NOT_READY;
    } else if (menu.group == MENU_TIMER) {
        uint16_t seconds = menu.draft[0] * 60U + menu.draft[1];

        result = app_timer_start(seconds) ? NIXIE_OK : NIXIE_INVALID_ARGUMENT;
    } else {
        result = menu.changed ? prv_menu_access(true) : NIXIE_OK;
    }

    menu.direction = 0;
    menu.saving = result == NIXIE_BUSY;
    if (result == NIXIE_OK) {
        if (!app_alarm_status()->night) {
            (void)app_sound_burst(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_DURATION_MS, 2U);
        }
        if (menu.group == MENU_TIMER) {
            app_ui_show_timer(now);
            return;
        }
        if (menu.changed && !prv_menu_is_calendar()) {
            app_settings_request_save();
        }
        prv_menu_leave_editor(now, menu.changed);
    } else if (result != NIXIE_BUSY) {
        menu.error = true;
        menu.error_ms = now;
    }
}

/**
 * \brief           Open the selected item or advance to its next editable field
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_ok(uint32_t now) {
    menu.focus_ms = now;
    app_ui_effect_reset();
    if (menu.level == MENU_GROUPS && menu_items[menu.group].count != 0U) {
        menu.level = MENU_ITEMS;
        menu.item = 0U;
        return;
    }
    if (menu.level == MENU_EDIT) {
        uint8_t count = prv_menu_cursor_count();

        if (count == 1U) {
            prv_menu_commit(now);
        } else {
            menu.cursor = (menu.cursor + 1U) % count;
            if (!app_alarm_status()->night) {
                (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_DURATION_MS);
            }
        }
        return;
    }
    if (menu.group == MENU_TIMER && app_alarm_status()->timer != APP_TIMER_IDLE) {
        app_ui_show_timer(now);
        return;
    }
    menu.changed = false;
    menu.changed_pairs = 0U;
    if (menu.level == MENU_GROUPS) {
        menu.item = 0U;
    }
    if (prv_menu_access(false) != NIXIE_OK) {
        menu.error = true;
        menu.error_ms = now;
        return;
    }
    menu.level = MENU_EDIT;
    menu.initial = menu.draft[0];
    menu.cursor = 0U;
    if (menu.group == MENU_LIGHT || prv_menu_setting() == SETTING_NIGHT_LIGHT) {
        (void)prv_access_light(prv_menu_setting(), &menu.draft[0], LIGHT_SETTING_PREVIEW);
    }
}

/**
 * \brief           Handle a short Back action at the current level
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_menu_back(uint32_t now) {
    if (menu.level == MENU_EDIT) {
        prv_menu_leave_editor(now, false);
    } else if (menu.level == MENU_ITEMS) {
        if (menu.group == MENU_SERVICE) {
            menu.group = MENU_DISPLAY;
        }
        menu.level = MENU_GROUPS;
        menu.focus_ms = now;
    } else {
        app_ui_resume_time(now);
    }
}

/**
 * \brief           Open the group list or go directly to the brightness draft
 * \param[in]       now: Monotonic time in milliseconds
 * \param[in]       quick: Enter the brightness shortcut when true
 */
void app_ui_menu_open(uint32_t now, bool quick) {
    app_ui_menu_reset();
    app_light_set_indicator(NULL);
    menu.level = MENU_GROUPS;
    menu.group = MENU_DISPLAY;
    menu.focus_ms = now;
    menu.activity_ms = now;
    if (quick) {
        menu.level = MENU_ITEMS;
        prv_menu_ok(now);
        menu.quick = menu.level == MENU_EDIT;
    }
}

/**
 * \brief           Handle a menu gesture once the UI has consumed wake and long-press releases
 * \param[in]       key: UI key
 * \param[in]       event: Press, short release or long press
 * \param[in]       now: Monotonic time in milliseconds
 */
void app_ui_menu_input(app_ui_key_t key, app_ui_event_t event, uint32_t now) {
    menu.activity_ms = now;
    if (event == APP_UI_EVENT_PRESS) {
        menu.direction = 0;
        menu.error = false;
    }
    if (key == APP_UI_KEY_LEFT || key == APP_UI_KEY_RIGHT) {
        int8_t direction = key == APP_UI_KEY_RIGHT ? 1 : -1;

        if (event == APP_UI_EVENT_PRESS) {
            prv_menu_step(direction, now);
            if (!app_alarm_status()->night) {
                if (menu.level == MENU_EDIT && prv_menu_setting() == SETTING_SOUND_VOLUME) {
                    app_sound_preview_volume(
                        (uint8_t)menu.draft[0],
                        APP_CFG_SOUND_FREQUENCY_HZ,
                        APP_CFG_SOUND_DURATION_MS
                    );
                } else {
                    (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_SOUND_DURATION_MS);
                }
            }
            if (menu.level == MENU_EDIT && !menu.saving && prv_editor()->editor != EDIT_SWITCH) {
                menu.direction = direction;
                menu.hold_ms = now;
                menu.last_step_ms = now;
            }
        } else if (event == APP_UI_EVENT_RELEASE && direction == menu.direction) {
            menu.direction = 0;
        }
        return;
    }
    if (event == APP_UI_EVENT_PRESS) {
        return;
    }
    if (key == APP_UI_KEY_FN) {
        if (menu.level == MENU_EDIT && !app_alarm_status()->night) {
            (void)app_sound_beep(APP_CFG_SOUND_CANCEL_HZ, APP_CFG_SOUND_CANCEL_MS);
        }
        if (menu.quick || event == APP_UI_EVENT_LONG_PRESS) {
            app_ui_resume_time(now);
        } else {
            prv_menu_back(now);
        }
    } else if (event == APP_UI_EVENT_LONG_PRESS && menu.level == MENU_GROUPS) {
        menu.group = MENU_SERVICE;
        prv_menu_ok(now);
    } else if (event == APP_UI_EVENT_LONG_PRESS && menu.level == MENU_EDIT) {
        if (!menu.saving) {
            prv_menu_commit(now);
        }
    } else if (event == APP_UI_EVENT_RELEASE && !menu.saving) {
        prv_menu_ok(now);
    }
}

/**
 * \brief           Render the current menu level and fade its focused digit
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_show_menu(uint32_t now) {
    const app_display_profile_t* profile = app_display_profile();
    const app_display_layout_t* layout = profile->layout;
    const nixie_board_t* board = &profile->board;
    app_display_frame_t frame = {.element_count = board->element_count, .use_profile_output = true};
    const setting_range_t* range = menu.level == MENU_EDIT ? prv_editor() : NULL;
    uint16_t focus_leds = 0U;
    uint8_t group_code = menu.group == MENU_SERVICE ? 99U : (uint8_t)(menu.group + 1U);
    uint8_t focus = 0U;
    uint8_t width = 0U;

    memset(frame.symbols, NIXIE_SYMBOL_BLANK, sizeof(frame.symbols));
    if (menu.error && (uint32_t)(now - menu.error_ms) < APP_CFG_MENU_ERROR_MS) {
        if ((now - menu.error_ms) % (APP_CFG_MENU_ERROR_MS / 2U) < APP_CFG_MENU_ERROR_MS / 4U) {
            app_ui_put_pair(frame.symbols, layout->digit_count - APP_UI_DIGITS_PER_PAIR, 0U);
        }
        if (menu.group != MENU_LIGHT) {
            app_light_set_preview(NULL, 0U);
        }
        (void)app_ui_present_view(&frame, true);
        return;
    }
    if (menu.level == MENU_GROUPS) {
        app_ui_put_pair(frame.symbols, layout->digit_count - APP_UI_DIGITS_PER_PAIR, group_code);
    } else if (menu.level == MENU_ITEMS) {
        app_ui_put_pair(frame.symbols, 0U, group_code);
        app_ui_put_pair(frame.symbols, layout->digit_count - APP_UI_DIGITS_PER_PAIR, menu.item + 1U);
        app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
        if (menu.group == MENU_SERVICE) {
            app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_TOP);
        }
    } else if (range->editor == EDIT_PAIRS) {
        uint8_t start = menu.cursor >= layout->digit_count / APP_UI_DIGITS_PER_PAIR ? 1U : 0U;
        uint8_t count = range->digits * APP_UI_DIGITS_PER_PAIR;

        for (uint8_t idx = 0U; idx < count && idx < layout->digit_count; idx += APP_UI_DIGITS_PER_PAIR) {
            app_ui_put_pair(frame.symbols, idx, (uint8_t)menu.draft[start + idx / APP_UI_DIGITS_PER_PAIR]);
        }
        app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_BOTTOM);
        if (menu.group != MENU_DATE) {
            app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_LEFT_TOP);
        }
        if (count == APP_UI_TIME_HMS_DIGITS && layout->digit_count == APP_UI_TIME_HMS_DIGITS) {
            app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_RIGHT_BOTTOM);
            if (menu.group == MENU_TIME) {
                app_ui_set_point(frame.symbols, APP_DISPLAY_POINT_RIGHT_TOP);
            }
        }
        focus = (menu.cursor - start) * APP_UI_DIGITS_PER_PAIR;
        width = APP_UI_DIGITS_PER_PAIR;
    } else {
        setting_id_t setting = prv_menu_setting();
        uint16_t value = range->editor == EDIT_LEVEL ? prv_percent(menu.draft[0], range->maximum) : menu.draft[0];
        uint8_t digits = range->digits != 0U ? range->digits : (value >= 10U ? 2U : 1U);
        /* The five-digit service value scrolls left on Base at the highest place. */
        uint8_t shift = menu.cursor >= layout->digit_count ? 1U : 0U;
        uint8_t visible = digits > layout->digit_count ? layout->digit_count : digits;
        bool preview_ready = menu.direction == 0 && now - menu.focus_ms >= APP_CFG_EFFECT_PREVIEW_DELAY_MS;

        if (setting == SETTING_LIGHT_EFFECT && preview_ready) {
            /* A digit on every tube exposes the full LED chain through the normal visibility mask. */
            for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
                frame.symbols[layout->digits[idx]] = (uint8_t)value;
            }
            (void)app_ui_present_view(&frame, true);
            return;
        }
        if (setting == SETTING_DISPLAY_BRIGHTNESS || setting == SETTING_NIGHT_DISPLAY) {
            /* Keep zero readable so the user can always get back to a lit setting. */
            if (menu.draft[0] != 0U) {
                frame.dimming_pm = NIXIE_BRIGHTNESS_MAX - menu.draft[0];
            }
        } else if (setting >= SETTING_DISPLAY_EFFECT && setting <= SETTING_DISPLAY_SECONDS && preview_ready) {
            /* Keep unrelated animations still so the selected effect is easy to see. */
            app_ui_effect_settings_t draft = {
                .effect = APP_UI_EFFECT_NORMAL,
                .points = APP_UI_POINTS_STEADY,
                .seconds = APP_UI_EFFECT_NORMAL,
                .dots = APP_UI_DOTS_OFF,
            };

            uint8_t* field = prv_effect_field(&draft);

            if (field == NULL) {
                return;
            }
            *field = (uint8_t)menu.draft[0];
            app_light_set_preview(NULL, 0U);
            app_ui_preview_effect(
                &draft,
                now - menu.focus_ms - APP_CFG_EFFECT_PREVIEW_DELAY_MS,
                setting == SETTING_DISPLAY_SECONDS,
                setting == SETTING_DISPLAY_EXERCISE
            );
            return;
        }

        for (uint8_t idx = 0U; idx < visible; ++idx) {
            uint8_t position = layout->digit_count - 1U - idx;

            frame.symbols[layout->digits[position]] = (uint8_t)(value / decimal_places[idx + shift] % 10U);
        }
        width = prv_menu_cursor_count() == 1U ? visible : 1U;
        focus = layout->digit_count - width - menu.cursor + shift;
    }

    if (width != 0U) {
        uint32_t half_ms = APP_CFG_MENU_FADE_MS / 2U;
        uint32_t phase = (now - menu.focus_ms) % APP_CFG_MENU_FADE_MS;
        uint32_t distance = phase < half_ms ? half_ms - phase : phase - half_ms;
        uint8_t fade = menu.direction == 0 ? app_ui_fade_attenuation(distance, half_ms, APP_UI_POLL_MS) : 0U;

        for (uint8_t idx = focus; idx < focus + width; ++idx) {
            uint8_t anode = board->elements[layout->digits[idx]].anode_channel;

            frame.attenuation[anode] = fade;
            focus_leds |= layout->digit_led_masks[idx];
        }
        if (menu.group != MENU_LIGHT && prv_menu_setting() != SETTING_NIGHT_LIGHT) {
            app_light_set_preview(NULL, focus_leds);
        }
    }
    (void)app_ui_present_view(&frame, true);
}

/**
 * \brief           Maintain the open menu even while display output is suspended
 * \param[in]       now: Monotonic time in milliseconds
 * \param[in]       poll: Whether the next display poll is due
 * \param[in]       can_render: Whether the display is enabled
 */
void app_ui_menu_process(uint32_t now, bool poll, bool can_render) {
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
        app_ui_resume_time(now);
        return;
    }
    if (!poll) {
        return;
    }
    if (menu.saving) {
        prv_menu_commit(now);
        if (!app_ui_menu_active()) {
            return;
        }
    }
    if (can_render) {
        prv_show_menu(now);
    }
}
