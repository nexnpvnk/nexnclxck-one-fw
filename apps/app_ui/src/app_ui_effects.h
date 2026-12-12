#ifndef APP_UI_EFFECTS_H
#define APP_UI_EFFECTS_H

#include "app_ui_internal.h"

#define APP_UI_DIGITS_PER_PAIR 2U
#define APP_UI_TIME_HM_DIGITS  (2U * APP_UI_DIGITS_PER_PAIR)
#define APP_UI_TIME_HMS_DIGITS (3U * APP_UI_DIGITS_PER_PAIR)
#define APP_UI_POLL_MS         20U

nixie_status_t app_ui_effect_present(
    const app_display_frame_t* target,
    screen_t view,
    uint32_t now,
    const app_ui_effect_settings_t* preview,
    bool* temporary
);
void app_ui_effect_reset(void);
uint8_t app_ui_fade_attenuation(uint32_t distance_ms, uint32_t half_ms, uint32_t dark_half_ms);

#endif /* APP_UI_EFFECTS_H */
