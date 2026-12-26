
#ifndef APP_LIGHT_H
#define APP_LIGHT_H

#include <stdbool.h>
#include <stdint.h>

#include "ledfx.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    ledfx_effect_t effect;
    ledfx_rgb_t primary;
    ledfx_rgb_t secondary;
    uint8_t speed;                /* 0..255; higher is faster. */
    uint8_t brightness;           /* User setting, 0..255. */
    uint8_t effective_brightness; /* Global level before per-pixel masks and effects. */
    uint8_t led_count;
} app_light_status_t;

/* Initialize the lighting application for the active LED count. */
bool app_light_init(uint8_t led_count);

/* Foreground-only. Restore startup parameters and restart the effect phase.
 * Preserve LED count and transport state. Returns false if not initialized. */
bool app_light_reset(void);

/* Call regularly from the foreground superloop. */
void app_light_process(void);

bool app_light_set_effect(ledfx_effect_t effect);
bool app_light_set_colors(ledfx_rgb_t primary, ledfx_rgb_t secondary);
/* Speed and brightness use the full 0..255 range in the application and renderer. */
bool app_light_set_speed(uint8_t speed);
bool app_light_set_brightness(uint8_t brightness);
void app_light_set_limit(uint8_t limit);
/* Allow only the LEDs belonging to visible digits, independently of preview and color. */
void app_light_set_visible(uint16_t leds);
/* Temporary static color for a sensor view. NULL restores the running effect. */
void app_light_set_indicator(const ledfx_rgb_t* color);

/* Foreground-only. Copy a temporary lighting draft, or pass NULL to render the
 * committed settings with the indicated focus LEDs. NULL and a zero mask clear both. */
void app_light_set_preview(const app_light_status_t* draft, uint16_t focus_leds);
/* End temporary lighting. When applied, keep the visible phase if the
 * previewed effect and speed match the committed settings. */
void app_light_end_preview(bool applied);

/* Foreground-only. Read requested settings and the effective level, independent of DMA completion.
 * Returns false for NULL or before successful initialization. */
bool app_light_get_status(app_light_status_t* status);

#ifdef __cplusplus
}
#endif

#endif /* APP_LIGHT_H */
