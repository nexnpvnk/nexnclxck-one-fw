
#include "app_light.h"

#include "app_config.h"
#include "bsp_time.h"
#include "bsp_ws2812.h"

#include <stddef.h>
#include <string.h>

#define APP_LIGHT_FRAME_MS  33U
#define APP_LIGHT_FOCUS_DIM 4U

_Static_assert((unsigned)APP_CFG_LIGHT_EFFECT < LEDFX_EFFECT_COUNT, "Unknown factory lighting effect");
_Static_assert(
    APP_CFG_LIGHT_SPEED <= UINT8_MAX && APP_CFG_LIGHT_BRIGHTNESS <= UINT8_MAX,
    "Lighting speed and brightness must fit in a byte"
);

/* Compare the complete RGB representation without reading padding. */
_Static_assert(sizeof(bsp_ws2812_rgb_t) == 3U, "WS2812 RGB must contain three packed bytes");
_Static_assert(BSP_WS2812_MAX_LEDS <= 16U, "WS2812 indices must fit in the focus mask");

static bsp_ws2812_rgb_t desired_frame[BSP_WS2812_MAX_LEDS];
static bsp_ws2812_rgb_t last_sent[BSP_WS2812_MAX_LEDS];

static ledfx_config_t config;
static app_light_status_t preview;
static uint16_t focus_mask;
static uint16_t visible_mask;
static bool preview_active;

static uint64_t effect_elapsed_ms;
static uint64_t preview_elapsed_ms;
static uint32_t effect_updated_ms;
static uint32_t last_render_ms;

static uint8_t led_count;
static uint8_t brightness;
static uint8_t brightness_limit = UINT8_MAX;
static ledfx_rgb_t indicator;
static bool indicator_active;

static bool initialized;
static bool dirty;
static bool pending;
static bool have_sent;
static uint32_t observed_ws2812_errors;

/**
 * \brief           Advance the effect and active preview using the same clock
 * \param[in]       now: Current BSP timestamp in milliseconds
 */
static void prv_update_effect_time(uint32_t now) {
    uint32_t elapsed_ms = now - effect_updated_ms;

    effect_elapsed_ms += elapsed_ms;
    if (preview_active) {
        preview_elapsed_ms += elapsed_ms;
    }
    effect_updated_ms = now;
}

/**
 * \brief           Preserve completed steps and fractional phase at a new speed
 * \param[in]       elapsed_ms: Effect time at the previous speed
 * \param[in]       effect: Effect shared by both speeds
 * \param[in]       old_speed: Previous speed
 * \param[in]       new_speed: Requested speed
 * \return          Effect time at the requested speed
 */
static uint64_t prv_rescale_effect_time(
    uint64_t elapsed_ms,
    ledfx_effect_t effect,
    uint8_t old_speed,
    uint8_t new_speed
) {
    uint32_t old_period_ms;

    if (old_speed == new_speed) {
        return elapsed_ms;
    }
    old_period_ms = ledfx_effect_period_ms(effect, old_speed);
    return old_period_ms != 0U ? elapsed_ms * ledfx_effect_period_ms(effect, new_speed) / old_period_ms : elapsed_ms;
}

bool app_light_init(uint8_t count) {
    if (initialized) {
        return count == led_count;
    }

    if (count == 0U || count > BSP_WS2812_MAX_LEDS || !bsp_ws2812_init()) {
        return false;
    }

    observed_ws2812_errors = bsp_ws2812_error_count();

    led_count = count;

    pending = false;
    have_sent = false;
    initialized = true;

    return app_light_reset();
}

bool app_light_reset(void) {
    if (!initialized) {
        return false;
    }

    config = (ledfx_config_t){
        .effect = APP_CFG_LIGHT_EFFECT,
        .primary = APP_CFG_LIGHT_PRIMARY,
        .secondary = APP_CFG_LIGHT_SECONDARY,
        .speed = APP_CFG_LIGHT_SPEED,
        .seed = 0x2812U,
    };

    brightness = APP_CFG_LIGHT_BRIGHTNESS;

    prv_update_effect_time(bsp_time_ms());
    effect_elapsed_ms = 0U;
    last_render_ms = effect_updated_ms;

    dirty = true;

    return true;
}

bool app_light_set_effect(ledfx_effect_t effect) {
    if (!initialized || (unsigned)effect >= LEDFX_EFFECT_COUNT) {
        return false;
    }

    if (config.effect != effect) {
        prv_update_effect_time(bsp_time_ms());
        config.effect = effect;
        effect_elapsed_ms = 0U;
        dirty = true;
    }

    return true;
}

bool app_light_set_colors(ledfx_rgb_t primary, ledfx_rgb_t secondary) {
    if (!initialized) {
        return false;
    }

    config.primary = primary;
    config.secondary = secondary;

    dirty = true;
    return true;
}

/**
 * \brief           Change effect speed while preserving its current phase
 * \param[in]       speed: Speed in the range `0..255`
 * \return          `true` on success, or `false` before initialization
 */
bool app_light_set_speed(uint8_t speed) {
    if (!initialized) {
        return false;
    }

    if (config.speed != speed) {
        prv_update_effect_time(bsp_time_ms());
        effect_elapsed_ms = prv_rescale_effect_time(effect_elapsed_ms, config.effect, config.speed, speed);
        config.speed = speed;
        dirty = true;
    }

    return true;
}

/**
 * \brief           Change output brightness without changing the effect timeline
 * \param[in]       value: Brightness in the range `0..255`
 * \return          `true` on success, or `false` before initialization
 */
bool app_light_set_brightness(uint8_t value) {
    if (!initialized) {
        return false;
    }

    if (brightness != value) {
        brightness = value;
        dirty = true;
    }

    return true;
}

/**
 * \brief           Limit the rendered brightness independently of the day settings
 * \param[in]       limit: Maximum output level, 255 removes the limit
 */
void app_light_set_limit(uint8_t limit) {
    if (brightness_limit != limit) {
        brightness_limit = limit;
        dirty = true;
    }
}

/**
 * \brief           Mask the final output without restarting the current effect
 * \param[in]       leds: Chain positions under active digits
 */
void app_light_set_visible(uint16_t leds) {
    if (visible_mask != leds) {
        visible_mask = leds;
        dirty = true;
    }
}

/**
 * \brief           Override the rendered color without changing the saved effect or its phase
 * \param[in]       color: Sensor color to copy or `NULL` to remove it
 */
void app_light_set_indicator(const ledfx_rgb_t* color) {
    if (color != NULL) {
        if (indicator_active && memcmp(&indicator, color, sizeof(indicator)) == 0) {
            return;
        }
        indicator = *color;
    } else if (!indicator_active) {
        return;
    }
    indicator_active = color != NULL;
    dirty = true;
}

void app_light_set_preview(const app_light_status_t* draft, uint16_t focus_leds) {
    if (!initialized) {
        return;
    }
    focus_leds = draft == NULL ? focus_leds & (uint16_t)((1UL << led_count) - 1UL) : 0U;
    if (draft != NULL) {
        ledfx_effect_t old_effect = preview_active ? preview.effect : config.effect;
        uint8_t old_speed = preview_active ? preview.speed : config.speed;

        prv_update_effect_time(bsp_time_ms());
        if (draft->effect != old_effect) {
            preview_elapsed_ms = 0U;
        } else {
            uint64_t elapsed_ms = preview_active ? preview_elapsed_ms : effect_elapsed_ms;

            preview_elapsed_ms = prv_rescale_effect_time(elapsed_ms, old_effect, old_speed, draft->speed);
        }
        preview = *draft;
    } else if (!preview_active && focus_mask == focus_leds) {
        return;
    }
    preview_active = draft != NULL;
    focus_mask = focus_leds;
    dirty = true;
}

/**
 * \brief           Clear temporary lighting and keep the phase of a committed preview
 * \param[in]       applied: Whether the editor applied the displayed settings
 */
void app_light_end_preview(bool applied) {
    if (applied && preview_active && preview.effect == config.effect && preview.speed == config.speed) {
        prv_update_effect_time(bsp_time_ms());
        effect_elapsed_ms = preview_elapsed_ms;
    }
    app_light_set_preview(NULL, 0U);
}

/**
 * \brief           Select the lighting level used by the renderer
 * \return          Preview brightness or the limited user level, in the range 0..255
 */
static uint8_t prv_effective_brightness(void) {
    if (preview_active) {
        return preview.brightness;
    }
    return brightness < brightness_limit ? brightness : brightness_limit;
}

/**
 * \brief           Read the configured lighting and the current global output level
 * \param[out]      status: Lighting settings and effective brightness
 * \return          True when the lighting application is initialized and status is valid
 */
bool app_light_get_status(app_light_status_t* status) {
    if (!initialized || status == NULL) {
        return false;
    }

    *status = (app_light_status_t){
        .effect = config.effect,
        .primary = config.primary,
        .secondary = config.secondary,
        .speed = config.speed,
        .brightness = brightness,
        .effective_brightness = prv_effective_brightness(),
        .led_count = led_count,
    };

    return true;
}

/**
 * \brief           Advance the effect, prepare changed frames and service the WS2812 transport
 */
void app_light_process(void) {
    size_t frame_size = (size_t)led_count * sizeof(desired_frame[0]);
    uint32_t errors;
    uint32_t now;
    bool transport_busy;
    bool animated;

    if (!initialized) {
        return;
    }

    /* Service transfer timeouts even when a static frame has no changes.
     * Read errors afterward so an aborted transfer is retried. */
    transport_busy = bsp_ws2812_is_busy();
    errors = bsp_ws2812_error_count();

    if (errors != observed_ws2812_errors) {
        observed_ws2812_errors = errors;

        /* Resubmit the frame after a failed physical transfer. */
        have_sent = false;
        dirty = true;
    }

    now = bsp_time_ms();
    prv_update_effect_time(now);

    animated = preview_active ? preview.effect != LEDFX_EFFECT_STATIC
                              : !indicator_active && config.effect != LEDFX_EFFECT_STATIC;
    if (dirty || (animated && (uint32_t)(now - last_render_ms) >= APP_LIGHT_FRAME_MS)) {
        ledfx_config_t rendered = config;
        ledfx_rgb_t pixels[BSP_WS2812_MAX_LEDS];
        uint64_t elapsed_ms = preview_active ? preview_elapsed_ms : effect_elapsed_ms;
        uint8_t level = prv_effective_brightness();

        if (preview_active) {
            rendered.effect = preview.effect;
            rendered.primary = preview.primary;
            rendered.secondary = preview.secondary;
            rendered.speed = preview.speed;
        } else if (indicator_active) {
            rendered.effect = LEDFX_EFFECT_STATIC;
            rendered.primary = indicator;
        }
        if (!ledfx_render(&rendered, pixels, led_count, elapsed_ms)) {
            return;
        }

        for (uint8_t idx = 0U; idx < led_count; ++idx) {
            ledfx_rgb_t color = pixels[idx];
            uint8_t pixel_level = level;

            if ((visible_mask & (1U << idx)) == 0U) {
                pixel_level = 0U;
            } else if (focus_mask != 0U) {
                if ((focus_mask & (1U << idx)) != 0U) {
                    color = rendered.primary;
                } else {
                    pixel_level /= APP_LIGHT_FOCUS_DIM;
                }
            }
            color = ledfx_color_scale(color, pixel_level);
            desired_frame[idx] = (bsp_ws2812_rgb_t){color.r, color.g, color.b};
        }

        pending = !have_sent || memcmp(desired_frame, last_sent, frame_size) != 0;
        last_render_ms = now;
        dirty = false;
    }

    if (pending && !transport_busy && bsp_ws2812_show(desired_frame, led_count)) {
        memcpy(last_sent, desired_frame, frame_size);
        have_sent = true;
        pending = false;
    }
}
