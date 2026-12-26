/**
 * \file            app_settings.c
 * \brief           Restore confirmed preferences and coordinate single-page Flash writes
 */

#include "app_settings.h"

#include "app_clock.h"
#include "app_config.h"
#include "app_display.h"
#include "app_hv.h"
#include "app_light.h"
#include "app_sound.h"
#include "bsp_settings.h"
#include "bsp_time.h"
#include "bsp_ws2812.h"

#include <string.h>

/* Change the tag whenever the on-flash layout or meaning of a field changes. */
#define SETTINGS_FORMAT 0x5302U
#define SAVE_RETRY_MS   1000U

_Static_assert((unsigned)APP_CFG_DISPLAY_EFFECT < APP_UI_EFFECT_COUNT, "Unknown factory digit transition");
_Static_assert((unsigned)APP_CFG_DISPLAY_POINTS < APP_UI_POINTS_COUNT, "Unknown factory separator effect");
_Static_assert((unsigned)APP_CFG_EXERCISE_MODE < APP_UI_EXERCISE_COUNT, "Unknown factory cathode exercise");

_Static_assert((unsigned)APP_CFG_SECONDS_EFFECT < APP_UI_EFFECT_COUNT, "Unknown seconds transition");
_Static_assert((unsigned)APP_CFG_DISPLAY_DOTS < APP_UI_DOTS_COUNT, "Unknown internal dot effect");

/* Store only accepted parameters, never previews or temporary brightness limits. */
typedef struct {
    uint16_t format;
    uint16_t hv_target_v;
    nixie_timing_t timing;
    app_schedule_t schedule;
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

_Static_assert(sizeof(preferences_t) == 58U, "Settings must have a fixed layout without padding");
_Static_assert(
    APP_CFG_AMBIENT_DISPLAY_ENABLED <= 1U && APP_CFG_AMBIENT_LIGHT_ENABLED <= 1U,
    "Automatic brightness switches must be 0 or 1"
);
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
    .format = SETTINGS_FORMAT,
    .hv_target_v = APP_CFG_HV_TARGET_V,
    .schedule.options =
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
            [UI_AMBIENT_DISPLAY] = APP_CFG_AMBIENT_DISPLAY_ENABLED,
            [UI_AMBIENT_LIGHT] = APP_CFG_AMBIENT_LIGHT_ENABLED,
        },
    .brightness_pm = APP_CFG_DISPLAY_BRIGHTNESS_PM,
    .schedule.alerts = {.hhmm = APP_CFG_ALARM_HHMM, .enabled = APP_CFG_ALARM_ENABLED, .chime = APP_CFG_CHIME_ENABLED},
    .effects =
        {
            .seconds = APP_CFG_SECONDS_EFFECT,
            .dots = APP_CFG_DISPLAY_DOTS,
            .effect = APP_CFG_DISPLAY_EFFECT,
            .points = APP_CFG_DISPLAY_POINTS,
            .exercise = APP_CFG_EXERCISE_MODE,
        },
    .sound = {.enabled = APP_CFG_SOUND_ENABLED, .volume_percent = APP_CFG_SOUND_VOLUME_PERCENT},
    .primary = APP_CFG_LIGHT_PRIMARY,
    .secondary = APP_CFG_LIGHT_SECONDARY,
    .effect = APP_CFG_LIGHT_EFFECT,
    .speed = APP_CFG_LIGHT_SPEED,
    .brightness = APP_CFG_LIGHT_BRIGHTNESS,
};

_Static_assert(APP_CFG_ALARM_HHMM <= 2359U && APP_CFG_ALARM_HHMM % 100U < 60U, "Invalid alarm time");
static uint32_t save_failed_ms;
static uint8_t save_attempts;

/**
 * \brief           Access the committed schedule in the foreground
 * \return          Live values shared by the menu and the scheduler
 */
app_schedule_t* app_settings_schedule(void) {
    return &preferences.schedule;
}

/**
 * \brief           Read confirmed display effects
 * \return          Modes used outside previews
 */
const app_ui_effect_settings_t* app_settings_effects(void) {
    return &preferences.effects;
}

/**
 * \brief           Check stored indices before using effect tables
 * \param[in]       modes: Display choices
 * \return          True when all indices are defined
 */
static bool prv_effects_valid(const app_ui_effect_settings_t* modes) {
    return modes->effect < APP_UI_EFFECT_COUNT &&
           modes->points < APP_UI_POINTS_COUNT &&
           modes->exercise < APP_UI_EXERCISE_COUNT &&
           modes->seconds < APP_UI_EFFECT_COUNT &&
           modes->dots < APP_UI_DOTS_COUNT;
}

/**
 * \brief           Reject unknown display modes before changing any field
 * \param[in]       new_settings: Requested display effects
 * \return          True for an accepted set of modes
 */
bool app_settings_set_effects(const app_ui_effect_settings_t* new_settings) {
    if (new_settings == NULL || !prv_effects_valid(new_settings)) {
        return false;
    }
    preferences.effects = *new_settings;
    return true;
}

/**
 * \brief           Restore confirmed preferences before the first HV start and illuminated frame
 */
void app_settings_init(void) {
    preferences_t saved;
    const app_display_profile_t* profile = app_display_profile();
    bool found = bsp_settings_read(&saved, sizeof(saved)) && saved.format == SETTINGS_FORMAT;

    preferences.timing = profile->timing;
    app_clock_restore_calibration(found ? saved.ppm : APP_CFG_RTC_TRIM_PPM);
    if (!found) {
        return;
    }
    if (!prv_effects_valid(&saved.effects)) {
        saved.effects = preferences.effects;
    }
    if (saved.schedule.options[UI_AMBIENT_DISPLAY] > 1U) {
        saved.schedule.options[UI_AMBIENT_DISPLAY] = APP_CFG_AMBIENT_DISPLAY_ENABLED;
    }
    if (saved.schedule.options[UI_AMBIENT_LIGHT] > 1U) {
        saved.schedule.options[UI_AMBIENT_LIGHT] = APP_CFG_AMBIENT_LIGHT_ENABLED;
    }
    /* The regulator still holds the factory target if the saved voltage is rejected. */
    (void)app_hv_set_voltage(saved.hv_target_v);

    /* Validate the pair against this panel before the first illuminated frame. */
    if (saved.brightness_pm > NIXIE_BRIGHTNESS_MAX) {
        saved.brightness_pm = profile->brightness_pm;
    }
    if (app_display_set_parameters(saved.brightness_pm, saved.timing.refresh_rate_hz, saved.timing.blanking_time_us) ==
        NIXIE_INVALID_TIMING) {
        saved.timing = profile->timing;
        (void)app_display_set_parameters(
            saved.brightness_pm,
            saved.timing.refresh_rate_hz,
            saved.timing.blanking_time_us
        );
    }
    preferences = saved;
    (void)app_light_set_effect((ledfx_effect_t)saved.effect);
    (void)app_light_set_colors(saved.primary, saved.secondary);
    (void)app_light_set_speed(saved.speed);
    (void)app_light_set_brightness(saved.brightness);
    (void)app_sound_set_settings(&saved.sound);
}

/**
 * \brief           Queue one write after an accepted change from the UI or console
 */
void app_settings_request_save(void) {
    save_attempts = 2U;
}

/**
 * \brief           Merge confirmed preferences from available modules and write only changed records
 * \return          True if Flash already matches the record or the write succeeded
 */
static bool prv_save_preferences(void) {
    preferences_t previous;
    app_light_status_t light;
    app_display_status_t display;
    app_hv_status_t hv;
    app_sound_settings_t sound;
    bool saved;

    if (app_hv_get_status(&hv)) {
        preferences.hv_target_v = hv.target_v;
    }
    if (app_display_get_status(&display)) {
        preferences.brightness_pm = display.brightness_pm;
        preferences.timing.refresh_rate_hz = display.refresh_rate_hz;
        preferences.timing.blanking_time_us = display.blanking_time_us;
    }
    preferences.ppm = app_clock_get_status().trim_target_ppm;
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
    if (bsp_settings_read(&previous, sizeof(previous)) && memcmp(&previous, &preferences, sizeof(preferences)) == 0) {
        return true;
    }

    /* Single-bank Flash stalls instruction fetch, including the ADC and scan ISRs. */
    app_hv_pause_for_flash();
    (void)app_display_process(false);
    saved = bsp_settings_write(&preferences, sizeof(preferences));
    app_hv_resume_after_flash();
    return saved;
}

/**
 * \brief           Wait for lighting DMA and allow one delayed retry after a failed Flash write
 * \return          Whether lighting must yield or the final attempt failed
 */
app_settings_result_t app_settings_process(void) {
    if (save_attempts == 0U || (save_attempts == 1U && (uint32_t)(bsp_time_ms() - save_failed_ms) < SAVE_RETRY_MS)) {
        return APP_SETTINGS_READY;
    }
    /* Checking the transport also services stuck DMA and the latch timeout. */
    if (bsp_ws2812_is_busy()) {
        return APP_SETTINGS_WAIT_LIGHT;
    }
    if (prv_save_preferences()) {
        save_attempts = 0U;
        return APP_SETTINGS_READY;
    }
    save_failed_ms = bsp_time_ms();
    --save_attempts;
    return save_attempts == 0U ? APP_SETTINGS_FAILED : APP_SETTINGS_READY;
}
