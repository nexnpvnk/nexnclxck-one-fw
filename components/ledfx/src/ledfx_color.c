
#include "ledfx.h"

static uint8_t prv_scale8(uint8_t value, uint8_t scale) {
    return (uint8_t)(((uint32_t)value * scale + 127U) / 255U);
}

ledfx_rgb_t ledfx_color_scale(ledfx_rgb_t color, uint8_t brightness) {
    return (ledfx_rgb_t){
        .r = prv_scale8(color.r, brightness),
        .g = prv_scale8(color.g, brightness),
        .b = prv_scale8(color.b, brightness),
    };
}

static uint8_t prv_blend8(uint8_t first, uint8_t second, uint8_t amount) {
    return (uint8_t)(((uint32_t)first * (255U - amount) + (uint32_t)second * amount + 127U) / 255U);
}

ledfx_rgb_t ledfx_color_blend(ledfx_rgb_t first, ledfx_rgb_t second, uint8_t amount) {
    return (ledfx_rgb_t){
        .r = prv_blend8(first.r, second.r, amount),
        .g = prv_blend8(first.g, second.g, amount),
        .b = prv_blend8(first.b, second.b, amount),
    };
}

ledfx_rgb_t ledfx_hsv_to_rgb(ledfx_hsv_t hsv) {
    if (hsv.s == 0U) {
        return (ledfx_rgb_t){hsv.v, hsv.v, hsv.v};
    }

    uint32_t hue = (uint32_t)hsv.h * 6U;

    uint8_t region = (uint8_t)(hue >> 8U);
    uint8_t fraction = (uint8_t)(hue & 0xFFU);

    uint8_t low = prv_scale8(hsv.v, (uint8_t)(255U - hsv.s));

    uint8_t falling = prv_scale8(hsv.v, (uint8_t)(255U - prv_scale8(hsv.s, fraction)));

    uint8_t rising = prv_scale8(hsv.v, (uint8_t)(255U - prv_scale8(hsv.s, (uint8_t)(255U - fraction))));

    switch (region) {
        case 0:
            return (ledfx_rgb_t){hsv.v, rising, low};
        case 1:
            return (ledfx_rgb_t){falling, hsv.v, low};
        case 2:
            return (ledfx_rgb_t){low, hsv.v, rising};
        case 3:
            return (ledfx_rgb_t){low, falling, hsv.v};
        case 4:
            return (ledfx_rgb_t){rising, low, hsv.v};
        default:
            return (ledfx_rgb_t){hsv.v, low, falling};
    }
}
