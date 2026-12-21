#ifndef APP_UI_H
#define APP_UI_H

#include "nixie.h"

typedef enum {
    APP_UI_KEY_LEFT = 0,
    APP_UI_KEY_RIGHT,
    APP_UI_KEY_OK,
    APP_UI_KEY_FN,
    APP_UI_KEY_COUNT,
} app_ui_key_t;

typedef enum {
    APP_UI_EVENT_PRESS = 0,
    APP_UI_EVENT_RELEASE,
    APP_UI_EVENT_LONG_PRESS,
} app_ui_event_t;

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

extern const char* const app_ui_effect_names[APP_UI_EFFECT_COUNT];
extern const char* const app_ui_dot_names[APP_UI_DOTS_COUNT];
extern const char* const app_ui_points_names[APP_UI_POINTS_COUNT];
extern const char* const app_ui_exercise_names[APP_UI_EXERCISE_COUNT];

/* Foreground-only. Settings are applied together. */
app_ui_effect_settings_t app_ui_get_effect_settings(void);
bool app_ui_set_effect_settings(const app_ui_effect_settings_t* settings);

/* Foreground-only. Call after app_display_init() even if it failed, so that
 * independent preferences are restored. A failed initialization disables UI. */
nixie_status_t app_ui_init(nixie_issue_t* issue);
bool app_ui_is_night(void);
void app_ui_request_save(void);
/* Call outside display rendering, before the next HV service pass.
 * Returns false once if a write and its deferred retry both fail. */
bool app_ui_save_pending(void);
/* Foreground-only. can_render is the illumination state from app_display_process().
 * False suppresses normal rendering and clears any interrupted exercise frame.
 * A transient RTC read failure retains ordinary accepted content. */
void app_ui_process(bool can_render);
/* Foreground-only. Queue one pass through the digits and any internal commas. */
nixie_status_t app_ui_request_cathode_exercise(void);
/* Foreground-only. Input reports PRESS, optionally one LONG_PRESS, then RELEASE.
 * UI chooses the action and sound. Events are handled even when rendering is
 * unavailable; invalid keys/events and calls before initialization are ignored.
 * LEFT/RIGHT browse normal views. OK opens settings. Short FN returns to time.
 * Release a long FN on the clock screen to synchronize to the nearest minute.
 * Hold OK on the clock for quick brightness, or in the group list for service.
 * Arrows edit immediately. OK advances a field or accepts a scalar. Long OK
 * applies the draft, FN discards it and long FN exits. During countdown,
 * OK toggles pause, long OK resets and FN hides it. A press dismisses an
 * active alarm or timer alert without performing the ordinary button action. */
void app_ui_handle_input(app_ui_key_t key, app_ui_event_t event);

#endif /* APP_UI_H */
