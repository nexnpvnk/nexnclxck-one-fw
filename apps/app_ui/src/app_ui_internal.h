/**
 * \file            app_ui_internal.h
 * \brief           Private screen, rendering and menu contracts of app_ui
 */

#ifndef APP_UI_INTERNAL_H
#define APP_UI_INTERNAL_H

#include "app_display.h"
#include "app_ui.h"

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
    UI_OPTION_COUNT,
};

typedef struct {
    uint16_t hhmm; /*!< Local alarm time in decimal HHMM. */
    bool enabled;  /*!< Ring daily. */
    bool chime;    /*!< Signal the top of each hour. */
} ui_alert_settings_t;

bool app_ui_menu_active(void);
void app_ui_menu_reset(void);
void app_ui_menu_open(uint32_t now, bool quick, uint16_t* options, ui_alert_settings_t* alerts);
void app_ui_menu_input(app_ui_key_t key, app_ui_event_t event, uint32_t now);
void app_ui_menu_process(uint32_t now, bool poll, bool can_render);

void app_ui_resume_time(uint32_t now);
bool app_ui_timer_open(uint32_t now, uint16_t seconds);
nixie_status_t app_ui_publish(const app_display_frame_t* frame);
bool app_ui_present_view(const app_display_frame_t* frame);
void app_ui_set_point(uint8_t* symbols, uint8_t point);
void app_ui_put_pair(uint8_t* symbols, uint8_t position, uint8_t value);
bool app_ui_put_unsigned(uint8_t* symbols, uint32_t value, uint8_t end);
uint8_t app_ui_numeric_top_point(void);
bool app_ui_has_dots(void);
void app_ui_preview_effect(const app_ui_effect_settings_t* draft, uint32_t elapsed, bool seconds_only, bool exercise);

#endif /* APP_UI_INTERNAL_H */
