#ifndef APP_UI_H
#define APP_UI_H

#include "app_settings.h"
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

extern const char* const app_ui_effect_names[APP_UI_EFFECT_COUNT];
extern const char* const app_ui_dot_names[APP_UI_DOTS_COUNT];
extern const char* const app_ui_points_names[APP_UI_POINTS_COUNT];
extern const char* const app_ui_exercise_names[APP_UI_EXERCISE_COUNT];

/* Foreground-only. Settings are applied together. */
bool app_ui_set_effect_settings(const app_ui_effect_settings_t* settings);

/* Call after restoring application settings. A failed initialization disables rendering. */
nixie_status_t app_ui_init(nixie_issue_t* issue);
bool app_ui_is_night(void);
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
