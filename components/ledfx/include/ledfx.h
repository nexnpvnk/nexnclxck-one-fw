
#ifndef LEDFX_H
#define LEDFX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* RGB and HSV encode color channels as bytes. */
typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} ledfx_rgb_t;

typedef struct {
    uint8_t h;
    uint8_t s;
    uint8_t v;
} ledfx_hsv_t;

typedef enum {
    LEDFX_EFFECT_STATIC = 0,
    LEDFX_EFFECT_BREATH,
    LEDFX_EFFECT_RAINBOW,
    LEDFX_EFFECT_FADE,
    LEDFX_EFFECT_FLICKER,
    LEDFX_EFFECT_COMET,
    LEDFX_EFFECT_COUNT,
} ledfx_effect_t;

typedef struct {
    ledfx_effect_t effect;
    ledfx_rgb_t primary;
    ledfx_rgb_t secondary;
    uint8_t speed; /* 0..255; higher is faster. */
    uint32_t seed;
} ledfx_config_t;

uint32_t ledfx_effect_period_ms(ledfx_effect_t effect, uint8_t speed);

bool ledfx_render(const ledfx_config_t* config, ledfx_rgb_t* pixels, size_t count, uint64_t elapsed_ms);

ledfx_rgb_t ledfx_hsv_to_rgb(ledfx_hsv_t hsv);

/* Amount and brightness use the full 0..255 range. */
ledfx_rgb_t ledfx_color_blend(ledfx_rgb_t a, ledfx_rgb_t b, uint8_t amount);

ledfx_rgb_t ledfx_color_scale(ledfx_rgb_t color, uint8_t brightness);

/* Canonical names indexed by ledfx_effect_t, with LEDFX_EFFECT_COUNT entries. */
extern const char* const ledfx_effect_names[];

#ifdef __cplusplus
}
#endif

#endif /* LEDFX_H */
