#ifndef APP_UI_EFFECTS_H
#define APP_UI_EFFECTS_H

#include "app_display.h"

#define APP_UI_DIGITS_PER_PAIR 2U
#define APP_UI_TIME_HM_DIGITS  (2U * APP_UI_DIGITS_PER_PAIR)
#define APP_UI_TIME_HMS_DIGITS (3U * APP_UI_DIGITS_PER_PAIR)
#define APP_UI_POLL_MS         20U
#define APP_UI_BREATHE_FAST_MS 500U

/* Numeric screen ID is used only to detect view changes. */
nixie_status_t app_ui_effect_present(
    const app_display_frame_t* target,
    uint8_t view,
    bool time_view,
    uint32_t now,
    bool* temporary
);
void app_ui_effect_reset(void);
uint8_t app_ui_breathe_attenuation(uint32_t elapsed_ms, uint32_t cycle_ms);

#endif /* APP_UI_EFFECTS_H */
