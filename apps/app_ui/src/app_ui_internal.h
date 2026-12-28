/**
 * \file            app_ui_internal.h
 * \brief           Private screen, rendering and menu contracts of app_ui
 */

#ifndef APP_UI_INTERNAL_H
#define APP_UI_INTERNAL_H

#include "app_display.h"
#include "app_ui.h"

bool app_ui_menu_active(void);
bool app_ui_menu_editing(void);
void app_ui_menu_reset(void);
void app_ui_menu_open(uint32_t now, bool quick);
void app_ui_menu_input(app_ui_key_t key, app_ui_event_t event, uint32_t now);
void app_ui_menu_process(uint32_t now, bool poll, bool can_render);

void app_ui_resume_time(uint32_t now);
void app_ui_show_timer(uint32_t now);
nixie_status_t app_ui_publish(const app_display_frame_t* frame);
bool app_ui_present_view(const app_display_frame_t* frame, bool temporary);
void app_ui_set_point(uint8_t* symbols, uint8_t point);
void app_ui_put_pair(uint8_t* symbols, uint8_t position, uint8_t value);
bool app_ui_has_dots(void);
void app_ui_preview_effect(const app_ui_effect_settings_t* draft, uint32_t elapsed, bool seconds_only, bool exercise);

#endif /* APP_UI_INTERNAL_H */
