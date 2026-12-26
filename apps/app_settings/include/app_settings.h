/**
 * \file            app_settings.h
 * \brief           Confirmed display modes, schedules and deferred persistence
 */

#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    APP_UI_EFFECT_NORMAL = 0,
    APP_UI_EFFECT_FADE,
    APP_UI_EFFECT_CROSSFADE,
    APP_UI_EFFECT_ROLL,
    APP_UI_EFFECT_DEPTH,
    APP_UI_EFFECT_SCROLLBACK,
    APP_UI_EFFECT_SLOT,
    APP_UI_EFFECT_HYBRID,
    APP_UI_EFFECT_WIPE,
    APP_UI_EFFECT_WAVE,
    APP_UI_EFFECT_TRAIN,
    APP_UI_EFFECT_RUBBER,
    APP_UI_EFFECT_GATES,
    APP_UI_EFFECT_EVAPORATE,
    APP_UI_EFFECT_BLACKOUT,
    APP_UI_EFFECT_GLITCH,
    APP_UI_EFFECT_COUNT,
} app_ui_effect_t;

typedef enum {
    APP_UI_DOTS_PROGRESS = 0,
    APP_UI_DOTS_OFF,
    APP_UI_DOTS_SINGLE,
    APP_UI_DOTS_COUNT,
} app_ui_dots_t;

typedef enum {
    APP_UI_POINTS_RTC = 0,
    APP_UI_POINTS_OFF,
    APP_UI_POINTS_STEADY,
    APP_UI_POINTS_DOUBLE,
    APP_UI_POINTS_PULSE,
    APP_UI_POINTS_RUN,
    APP_UI_POINTS_SNAKE,
    APP_UI_POINTS_RUBBER,
    APP_UI_POINTS_PENDULUM,
    APP_UI_POINTS_DUAL,
    APP_UI_POINTS_OFFSET,
    APP_UI_POINTS_COUNT,
} app_ui_points_t;

typedef enum {
    APP_UI_EXERCISE_ALL = 0,
    APP_UI_EXERCISE_SINGLE,
    APP_UI_EXERCISE_TIME,
    APP_UI_EXERCISE_COUNT,
} app_ui_exercise_t;

typedef struct {
    uint8_t effect;
    uint8_t points;
    uint8_t exercise;
    uint8_t seconds;
    uint8_t dots;
} app_ui_effect_settings_t;

typedef enum {
    SCREEN_TIME = 0,
    SCREEN_DATE,
    SCREEN_TEMPERATURE,
    SCREEN_HUMIDITY,
    SCREEN_PRESSURE,
    SCREEN_COUNT,
} screen_t;

/* Duration slots use screen_t indices. The order also defines the Flash layout. */
enum {
    UI_NIGHT_ENABLED = SCREEN_COUNT,
    UI_NIGHT_START,
    UI_NIGHT_END,
    UI_NIGHT_DISPLAY,
    UI_NIGHT_LIGHT,
    UI_NIGHT_AUTO,
    UI_AMBIENT_DISPLAY,
    UI_AMBIENT_LIGHT,
    UI_OPTION_COUNT,
};

typedef struct {
    uint16_t hhmm; /*!< Local alarm time in decimal HHMM. */
    bool enabled;  /*!< Ring daily. */
    bool chime;    /*!< Signal the top of each hour. */
} app_alarm_settings_t;

typedef struct {
    uint16_t options[UI_OPTION_COUNT]; /*!< Screen durations, night settings and automatic brightness. */
    app_alarm_settings_t alerts;       /*!< Daily alarm and hourly chime. */
} app_schedule_t;

/* Restore once after peripheral initialization, before starting UI and alarms. */
void app_settings_init(void);
/* Foreground only. Change scheduled values only when accepting an edit. */
app_schedule_t* app_settings_schedule(void);
const app_ui_effect_settings_t* app_settings_effects(void);
bool app_settings_set_effects(const app_ui_effect_settings_t* settings);
void app_settings_request_save(void);

typedef enum {
    APP_SETTINGS_READY,      /*!< Lighting may submit the next frame. */
    APP_SETTINGS_WAIT_LIGHT, /*!< Let the active transfer and latch finish before writing. */
    APP_SETTINGS_FAILED,     /*!< Both write attempts failed. Report once. */
} app_settings_result_t;

/* Call after processing commands and before submitting the next lighting frame. */
app_settings_result_t app_settings_process(void);

#endif /* APP_SETTINGS_H */
