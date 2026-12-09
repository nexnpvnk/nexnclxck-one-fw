#include "app_ui_effects.h"

#include "app_ui.h"

#include <stddef.h>
#include <string.h>

#define TRANSITION_STEP_MS    40U
#define CROSSFADE_MS          240U
#define FADE_RAMP_MS          160U
#define FADE_HALF_MS          (FADE_RAMP_MS + APP_UI_POLL_MS)
#define FADE_MS               (2U * FADE_HALF_MS)
#define BLACKOUT_STEPS        2U
#define GLITCH_CHANCE_DIVISOR 16U
#define CASCADE_DIGIT_OFFSET  3U
#define CASCADE_STOP_STAGGER  2U
#define CASCADE_SLOWDOWN      2U
#define POINT_CYCLE_MS        1000U
#define POINT_PHASE_COUNT     8U
#define POINT_PHASE_MS        (POINT_CYCLE_MS / POINT_PHASE_COUNT)
#define SHUFFLE_MULTIPLIER    1664525UL
#define SHUFFLE_INCREMENT     1013904223UL
#define SHUFFLE_SAMPLE_SHIFT  16U

const char* const app_ui_effect_names[APP_UI_EFFECT_COUNT] = {
    "normal",     "fade",      "crossfade", "roll",   "depth",  "scrollback", "slot",
    "cascade",    "hybrid",    "wipe",      "wave",   "train",  "rubber",     "gates",
    "highlights", "evaporate", "blackout",  "glitch", "random", "cycle",      "breathe",
};

const char* const app_ui_points_names[APP_UI_POINTS_COUNT] = {
    "rtc",
    "off",
    "steady",
    "double",
    "pulse",
    "run",
    "snake",
    "rubber",
    "pendulum",
    "dual",
    "offset",
};

const char* const app_ui_exercise_names[APP_UI_EXERCISE_COUNT] = {"all", "single", "time"};

static app_ui_effect_settings_t settings;

static struct {
    uint8_t previous[NIXIE_MAX_ELEMENTS];
    uint8_t from[NIXIE_MAX_ELEMENTS];
    uint32_t started_ms;
    uint32_t random;
    uint8_t order[APP_DISPLAY_MAX_DIGITS];
    uint8_t view;
    uint8_t mode;
    uint8_t cycle;
    bool keep_points;
    bool ready;
} transition;

/**
 * \brief           Read the current display effect settings
 * \return          The complete foreground settings.
 */
app_ui_effect_settings_t app_ui_get_effect_settings(void) {
    return settings;
}

/**
 * \brief           Validate and apply the complete effect settings
 * \param[in]       new_settings: Requested transition, separator and exercise modes.
 * \return          `true` if the settings were accepted.
 */
bool app_ui_set_effect_settings(const app_ui_effect_settings_t* new_settings) {
    if (new_settings == NULL ||
        new_settings->effect >= APP_UI_EFFECT_COUNT ||
        new_settings->points >= APP_UI_POINTS_COUNT ||
        new_settings->exercise >= APP_UI_EXERCISE_COUNT) {
        return false;
    }
    settings = *new_settings;
    app_ui_effect_reset();
    return true;
}

/** \brief Finish any transition and forget the previous view. */
void app_ui_effect_reset(void) {
    transition.ready = false;
    transition.mode = APP_UI_EFFECT_NORMAL;
}

/**
 * \brief           Ease an anode out of darkness before applying the common PWM curve
 * \param[in]       distance_ms: Distance from the darkest point, at most `half_ms`
 * \param[in]       half_ms: Distance to full brightness, at most `4000` milliseconds
 * \param[in]       dark_half_ms: Half of the dark hold, strictly less than `half_ms`
 * \return          Attenuation from `255` (dark) to `0` (full)
 */
static uint8_t prv_fade_attenuation(uint32_t distance_ms, uint32_t half_ms, uint32_t dark_half_ms) {
    uint32_t ramp_ms = half_ms - dark_half_ms;
    uint32_t ramp_squared = ramp_ms * ramp_ms;
    uint32_t lit_ms;

    if (distance_ms <= dark_half_ms) {
        return UINT8_MAX;
    }
    lit_ms = distance_ms - dark_half_ms;
    return (uint8_t)(UINT8_MAX - (lit_ms * lit_ms * UINT8_MAX + ramp_squared / 2U) / ramp_squared);
}

/**
 * \brief           Calculate one repeating full-to-dark-to-full cycle
 * \param[in]       elapsed_ms: Time since the effect or focus started
 * \param[in]       cycle_ms: Even cycle duration with room for two ramps and a dark hold
 * \return          Attenuation to apply to the selected anode or anodes
 */
uint8_t app_ui_breathe_attenuation(uint32_t elapsed_ms, uint32_t cycle_ms) {
    uint32_t half_ms = cycle_ms / 2U;
    uint32_t phase = elapsed_ms % cycle_ms;
    uint32_t distance_ms = phase < half_ms ? half_ms - phase : phase - half_ms;

    return prv_fade_attenuation(distance_ms, half_ms, APP_UI_POLL_MS);
}

/**
 * \brief           Shuffle the positions for a randomized transition
 * \param[in]       count: Number of numeric positions.
 * \param[in]       now: Monotonic time mixed into the random state.
 */
static void prv_shuffle(uint8_t count, uint32_t now) {
    uint32_t random = transition.random + now;

    /* Insert each position at a random index in the permutation so far. */
    for (uint8_t idx = 0U; idx < count; ++idx) {
        random = random * SHUFFLE_MULTIPLIER + SHUFFLE_INCREMENT;
        uint8_t selected = (uint8_t)((random >> SHUFFLE_SAMPLE_SHIFT) % (idx + 1U));

        transition.order[idx] = transition.order[selected];
        transition.order[selected] = idx;
    }
    transition.random = random;
}

/**
 * \brief           Map a digit to its physical cathode depth
 * \param[in]       order: The profile's permutation of digits.
 * \param[in]       digit: Digit to find.
 * \return          Zero-based depth.
 */
static uint8_t prv_depth_index(const uint8_t* order, uint8_t digit) {
    for (uint8_t idx = 0U; idx < NIXIE_DIGIT_COUNT; ++idx) {
        if (order[idx] == digit) {
            return idx;
        }
    }
    return digit;
}

/**
 * \brief           Render moving digits and retain positions that have reached the target
 * \param[in,out]   frame: Current target and output symbols.
 * \param[in]       profile: Active display geometry.
 * \param[in]       mode: Selected roll effect.
 * \param[in]       tick: Transition step.
 * \return          `true` if an intermediate frame was drawn.
 */
static bool prv_roll(app_display_frame_t* frame, const app_display_profile_t* profile, uint8_t mode, uint32_t tick) {
    const app_display_layout_t* layout = profile->layout;
    const uint8_t* digits = layout->digits;
    uint8_t count = layout->digit_count;
    const uint8_t* depth = mode == APP_UI_EFFECT_DEPTH ? profile->digit_depth_order : NULL;
    uint8_t cascade_digit = 0U;
    bool active = false;

    if (mode == APP_UI_EFFECT_CASCADE) {
        if (tick >= NIXIE_DIGIT_COUNT) {
            tick = NIXIE_DIGIT_COUNT + (tick - NIXIE_DIGIT_COUNT) / CASCADE_SLOWDOWN;
        }
        uint32_t phase = tick % NIXIE_DIGIT_COUNT;

        cascade_digit = phase == 0U ? 0U : NIXIE_DIGIT_COUNT - phase;
    }
    for (uint8_t idx = 0U; idx < count; ++idx) {
        uint8_t element = digits[idx];
        uint8_t old = transition.from[element];
        uint8_t next = frame->symbols[element];
        uint8_t start;
        int32_t distance;

        if (mode == APP_UI_EFFECT_CASCADE) {
            /* The first ten steps turn each reel once, then stop from left to right. */
            if (tick < NIXIE_DIGIT_COUNT + CASCADE_STOP_STAGGER * idx) {
                frame->symbols[element] = cascade_digit;
                active = true;
            }
            cascade_digit += CASCADE_DIGIT_OFFSET;
            if (cascade_digit >= NIXIE_DIGIT_COUNT) {
                cascade_digit -= NIXIE_DIGIT_COUNT;
            }
            continue;
        }
        if (next >= NIXIE_DIGIT_COUNT ||
            old == next ||
            ((mode == APP_UI_EFFECT_SCROLLBACK || mode == APP_UI_EFFECT_HYBRID) && next != 0U)) {
            continue;
        }
        if (mode == APP_UI_EFFECT_SLOT || mode == APP_UI_EFFECT_HYBRID) {
            start = next;
            distance = NIXIE_DIGIT_COUNT;
        } else if (old >= NIXIE_DIGIT_COUNT) {
            continue;
        } else if (depth != NULL) {
            uint8_t from = prv_depth_index(depth, old);
            uint8_t to = prv_depth_index(depth, next);

            distance = from > to ? from - to : to - from;
            if (tick < (uint32_t)distance) {
                frame->symbols[element] = depth[from > to ? from - tick : from + tick];
                active = true;
            }
            continue;
        } else {
            start = old;
            distance = (int32_t)old - next;
            if (distance < 0) {
                distance += (int32_t)NIXIE_DIGIT_COUNT;
            }
        }
        if (tick < (uint32_t)distance) {
            int32_t digit = (int32_t)start - (int32_t)tick;

            frame->symbols[element] = (uint8_t)(digit < 0 ? digit + (int32_t)NIXIE_DIGIT_COUNT : digit);
            active = true;
        }
    }
    return active;
}

/**
 * \brief           Move symbols across the display for train, gates and rubber effects
 * \param[out]      frame: Destination frame.
 * \param[in]       target: Incoming symbols, indexed by logical element.
 * \param[in]       digits: Logical elements in the animated range.
 * \param[in]       count: Number of positions in that range.
 * \param[in]       mode: Selected movement effect.
 * \param[in]       tick: Transition step.
 * \return          `true` if an intermediate frame was drawn.
 */
static bool prv_shift(
    app_display_frame_t* frame,
    const uint8_t* target,
    const uint8_t* digits,
    uint8_t count,
    uint8_t mode,
    uint32_t tick
) {
    uint8_t half = count / 2U;
    uint8_t triangle = count * (count + 1U) / 2U;
    uint8_t duration = mode == APP_UI_EFFECT_TRAIN ? count + 1U : mode == APP_UI_EFFECT_GATES ? count : 2U * triangle;
    bool rubber_incoming = tick >= triangle;
    uint8_t rubber_run = 0U;
    uint8_t rubber_moving = 0U;

    if (tick >= duration) {
        return false;
    }
    if (mode == APP_UI_EFFECT_RUBBER) {
        uint8_t remaining = rubber_incoming ? tick - triangle : tick;

        rubber_run = rubber_incoming ? count : 1U;
        while (remaining >= rubber_run) {
            remaining -= rubber_run;
            rubber_run = rubber_incoming ? rubber_run - 1U : rubber_run + 1U;
        }
        rubber_moving = rubber_incoming ? remaining : count - rubber_run + remaining;
    }
    for (uint8_t idx = 0U; idx < count; ++idx) {
        int32_t source = idx;
        bool incoming = false;

        switch (mode) {
            case APP_UI_EFFECT_TRAIN:
                source -= (int32_t)tick;
                if (source < -1) {
                    source += count + 1;
                    incoming = true;
                }
                break;
            case APP_UI_EFFECT_GATES: {
                int32_t shift = tick < half ? (int32_t)tick : (int32_t)tick - count;

                incoming = tick >= half;
                source += idx < half ? shift : -shift;
                if ((source < half) != (idx < half)) {
                    source = -1;
                }
                break;
            }
            default:
                incoming = rubber_incoming;
                if (idx == rubber_moving) {
                    source = incoming ? rubber_run - 1U : count - rubber_run;
                } else if (incoming ? idx < rubber_run : idx >= count - rubber_run) {
                    source = -1;
                }
                break;
        }
        const uint8_t* symbols = incoming ? target : transition.from;

        frame->symbols[digits[idx]] = source >= 0 && source < count ? symbols[digits[source]] : NIXIE_SYMBOL_BLANK;
    }
    return true;
}

/**
 * \brief           Render the active transition at the requested time
 * \param[in,out]   frame: Current target and output symbols.
 * \param[in]       target: Unanimated input frame.
 * \param[in]       profile: Active display geometry.
 * \param[in]       elapsed: Milliseconds since transition start.
 * \return          `true` if an intermediate frame was drawn.
 */
static bool prv_render(
    app_display_frame_t* frame,
    const app_display_frame_t* target,
    const app_display_profile_t* profile,
    uint32_t elapsed
) {
    const app_display_layout_t* layout = profile->layout;
    const uint8_t* digits = layout->digits;
    uint8_t count = layout->digit_count;
    uint8_t mode = transition.mode;
    uint32_t tick = elapsed / TRANSITION_STEP_MS;

    if (mode >= APP_UI_EFFECT_ROLL && mode <= APP_UI_EFFECT_CASCADE) {
        return prv_roll(frame, profile, mode, tick);
    }
    if (mode >= APP_UI_EFFECT_TRAIN && mode <= APP_UI_EFFECT_GATES) {
        return prv_shift(frame, target->symbols, digits, count, mode, tick);
    }
    if (mode == APP_UI_EFFECT_CROSSFADE || mode == APP_UI_EFFECT_HYBRID) {
        bool rolling = mode == APP_UI_EFFECT_HYBRID && prv_roll(frame, profile, mode, tick);

        if (elapsed < CROSSFADE_MS) {
            frame->blend = (uint8_t)(1U + elapsed * (UINT8_MAX - 1U) / CROSSFADE_MS);
            return true;
        }
        return rolling;
    }
    if (mode == APP_UI_EFFECT_FADE) {
        uint32_t distance_ms;
        uint8_t dim;
        bool fading_out;

        if (elapsed >= FADE_MS) {
            return false;
        }
        fading_out = elapsed < FADE_HALF_MS;
        distance_ms = fading_out ? FADE_HALF_MS - elapsed : elapsed - FADE_HALF_MS;
        dim = prv_fade_attenuation(distance_ms, FADE_HALF_MS, APP_UI_POLL_MS);

        for (uint8_t idx = 0U; idx < count; ++idx) {
            uint8_t element = digits[idx];
            uint8_t old = transition.from[element];

            if (old != frame->symbols[element]) {
                if (fading_out) {
                    frame->symbols[element] = old;
                }
                frame->attenuation[profile->board.elements[element].anode_channel] = dim;
            }
        }
        return true;
    }
    if (mode == APP_UI_EFFECT_BLACKOUT || mode == APP_UI_EFFECT_BREATHE) {
        bool blackout = mode == APP_UI_EFFECT_BLACKOUT;
        bool active = false;
        uint8_t dim;

        if (elapsed >= (blackout ? BLACKOUT_STEPS * TRANSITION_STEP_MS : APP_UI_BREATHE_FAST_MS)) {
            return false;
        }
        dim = blackout ? 0U : app_ui_breathe_attenuation(elapsed, APP_UI_BREATHE_FAST_MS);
        for (uint8_t idx = 0U; idx < count; ++idx) {
            uint8_t element = digits[idx];
            uint8_t next = target->symbols[element];

            if (next == transition.from[element] || (!blackout && next >= NIXIE_DIGIT_COUNT)) {
                continue;
            }
            if (blackout) {
                frame->symbols[element] = NIXIE_SYMBOL_BLANK;
                frame->dot_elements &= (uint16_t)~(1U << element);
            } else {
                frame->attenuation[profile->board.elements[element].anode_channel] = dim;
            }
            active = true;
        }
        return active;
    }
    if (mode == APP_UI_EFFECT_GLITCH) {
        if (tick != 0U) {
            return false;
        }
        /* The shuffled order chooses one of the changing numeric positions. */
        for (uint8_t idx = 0U; idx < count; ++idx) {
            uint8_t element = digits[transition.order[idx]];
            uint8_t old = transition.from[element];
            uint8_t next = target->symbols[element];
            uint8_t replacement;

            if (old == next || next >= NIXIE_DIGIT_COUNT) {
                continue;
            }
            replacement = (uint8_t)(transition.random % NIXIE_DIGIT_COUNT);
            while (replacement == old || replacement == next) {
                replacement = (uint8_t)((replacement + 1U) % NIXIE_DIGIT_COUNT);
            }
            frame->symbols[element] = replacement;
            return true;
        }
        return false;
    }

    /* A wipe substitutes one position at a time; the other modes add blanking. */
    if (tick >= (mode == APP_UI_EFFECT_WIPE ? count : 2U * count)) {
        return false;
    }
    for (uint8_t idx = 0U; idx < count; ++idx) {
        uint8_t position =
            (mode == APP_UI_EFFECT_HIGHLIGHTS || mode == APP_UI_EFFECT_EVAPORATE) ? transition.order[idx] : idx;
        uint8_t element = digits[position];
        uint32_t hide = mode == APP_UI_EFFECT_HIGHLIGHTS ? 2U * idx : idx;
        uint32_t show = mode == APP_UI_EFFECT_WIPE ? hide : mode == APP_UI_EFFECT_HIGHLIGHTS ? hide + 1U : count + idx;

        if (tick < hide) {
            frame->symbols[element] = transition.from[element];
        } else if (tick < show) {
            frame->symbols[element] = NIXIE_SYMBOL_BLANK;
        }
    }
    return true;
}

/* Each phase stores one bit per point. The first set is for one colon, the second for two. */
_Static_assert(POINT_PHASE_COUNT* APP_DISPLAY_POINT_COUNT == 32U, "Point patterns must fit in one word");

#define POINT_MASK_AT(phase, mask) ((uint32_t)(mask) << ((phase) * APP_DISPLAY_POINT_COUNT))
#define POINT_MASKS(a, b, c, d, e, f, g, h)                                                                            \
    (POINT_MASK_AT(0U, (a)) | POINT_MASK_AT(1U, (b)) | POINT_MASK_AT(2U, (c)) | POINT_MASK_AT(3U, (d)) |               \
     POINT_MASK_AT(4U, (e)) | POINT_MASK_AT(5U, (f)) | POINT_MASK_AT(6U, (g)) | POINT_MASK_AT(7U, (h)))

static const uint32_t point_masks[APP_UI_POINTS_COUNT][2] = {
    [APP_UI_POINTS_STEADY] = {UINT32_MAX, UINT32_MAX},
    [APP_UI_POINTS_DOUBLE] = {POINT_MASKS(3, 0, 3, 0, 0, 0, 0, 0), POINT_MASKS(15, 0, 15, 0, 0, 0, 0, 0)},
    [APP_UI_POINTS_PULSE] = {UINT32_MAX, UINT32_MAX},
    [APP_UI_POINTS_RUN] = {POINT_MASKS(1, 1, 2, 2, 1, 1, 2, 2), POINT_MASKS(1, 2, 4, 8, 1, 2, 4, 8)},
    [APP_UI_POINTS_SNAKE] = {POINT_MASKS(1, 3, 2, 0, 1, 3, 2, 0), POINT_MASKS(1, 3, 6, 12, 8, 0, 0, 0)},
    [APP_UI_POINTS_RUBBER] = {POINT_MASKS(1, 3, 3, 3, 3, 3, 1, 0), POINT_MASKS(1, 3, 7, 15, 15, 7, 3, 1)},
    [APP_UI_POINTS_PENDULUM] = {POINT_MASKS(1, 1, 1, 1, 2, 2, 2, 2), POINT_MASKS(1, 2, 4, 8, 8, 4, 2, 1)},
    [APP_UI_POINTS_DUAL] = {POINT_MASKS(1, 1, 1, 1, 2, 2, 2, 2), POINT_MASKS(5, 5, 5, 5, 10, 10, 10, 10)},
    [APP_UI_POINTS_OFFSET] = {POINT_MASKS(1, 1, 3, 3, 2, 2, 0, 0), POINT_MASKS(9, 9, 9, 9, 6, 6, 6, 6)},
};

/**
 * \brief           Apply the separator effect to the clock view
 * \param[in,out]   frame: Frame whose clock separators may be adjusted.
 * \param[in]       profile: Active display geometry.
 * \param[in]       now: Monotonic time in milliseconds.
 */
static void prv_points(app_display_frame_t* frame, const app_display_profile_t* profile, uint32_t now) {
    uint32_t cycle_ms;
    uint32_t pattern;
    uint16_t points = frame->blink_elements;
    uint8_t mode = settings.points;
    uint8_t attenuation = 0U;

    if (mode == APP_UI_POINTS_RTC || points == 0U) {
        return;
    }
    cycle_ms = now % POINT_CYCLE_MS;
    pattern = point_masks[mode][profile->layout->digit_count == APP_UI_TIME_HMS_DIGITS] >>
              ((cycle_ms / POINT_PHASE_MS) * APP_DISPLAY_POINT_COUNT);
    if (mode == APP_UI_POINTS_PULSE) {
        uint32_t rising_ms = cycle_ms < POINT_CYCLE_MS / 2U ? cycle_ms : POINT_CYCLE_MS - cycle_ms;

        attenuation = prv_fade_attenuation(rising_ms, POINT_CYCLE_MS / 2U, 0U);
    }

    frame->blink_elements = 0U;
    for (uint8_t idx = 0U; idx < APP_DISPLAY_POINT_COUNT; ++idx) {
        uint8_t element = profile->layout->points[idx];

        if (element != NIXIE_CHANNEL_UNASSIGNED && (points & (1U << element)) != 0U) {
            if ((pattern & (1U << idx)) == 0U) {
                frame->symbols[element] = NIXIE_SYMBOL_BLANK;
            } else if (mode == APP_UI_POINTS_PULSE) {
                frame->attenuation[profile->board.elements[element].anode_channel] = attenuation;
            }
        }
    }
}

/**
 * \brief           Publish the current view and advance its transition
 * \param[in]       target: Latest unanimated view content.
 * \param[in]       view: Identifier of the active screen.
 * \param[in]       time_view: Whether the target is the clock view with animated separators.
 * \param[in]       now: Monotonic time in milliseconds.
 * \param[out]      temporary: Whether an accepted frame shows intermediate content.
 * \return          The result from `app_display_present()`.
 */
nixie_status_t app_ui_effect_present(
    const app_display_frame_t* target,
    uint8_t view,
    bool time_view,
    uint32_t now,
    bool* temporary
) {
    const app_display_profile_t* profile = app_display_profile();
    const app_display_layout_t* layout = profile->layout;
    app_display_frame_t frame = *target;
    nixie_status_t result;
    bool active = false;

    if (transition.ready && transition.mode == APP_UI_EFFECT_NORMAL && settings.effect != APP_UI_EFFECT_NORMAL) {
        bool changed = view != transition.view;

        for (uint8_t idx = 0U; idx < layout->digit_count && !changed; ++idx) {
            uint8_t element = layout->digits[idx];

            changed = target->symbols[element] != transition.previous[element];
        }
        if (changed) {
            uint32_t sample;
            uint8_t mode = settings.effect;

            prv_shuffle(layout->digit_count, now);
            sample = transition.random >> SHUFFLE_SAMPLE_SHIFT;
            if (mode == APP_UI_EFFECT_RANDOM || mode == APP_UI_EFFECT_CYCLE) {
                const uint32_t consecutive = APP_UI_EFFECT_GLITCH - APP_UI_EFFECT_FADE + 1U;
                uint32_t index = (mode == APP_UI_EFFECT_RANDOM ? sample : transition.cycle++) % (consecutive + 1U);

                mode = index == consecutive ? APP_UI_EFFECT_BREATHE : (uint8_t)(APP_UI_EFFECT_FADE + index);
            } else if (mode == APP_UI_EFFECT_GLITCH && sample % GLITCH_CHANCE_DIVISOR != 0U) {
                mode = APP_UI_EFFECT_NORMAL;
            }
            if (mode != APP_UI_EFFECT_NORMAL) {
                memcpy(transition.from, transition.previous, sizeof(transition.from));
                transition.mode = mode;
                transition.keep_points =
                    mode == APP_UI_EFFECT_BLACKOUT ||
                    mode == APP_UI_EFFECT_GLITCH ||
                    mode == APP_UI_EFFECT_BREATHE ||
                    (time_view && view == transition.view);
                transition.started_ms = now;
            }
        }
    }
    if (transition.mode != APP_UI_EFFECT_NORMAL) {
        active = prv_render(&frame, target, profile, now - transition.started_ms);
        if (!active) {
            frame = *target;
            transition.mode = APP_UI_EFFECT_NORMAL;
        } else if (!transition.keep_points) {
            frame.dot_elements = 0U;
            frame.blink_elements = 0U;
            for (uint8_t idx = 0U; idx < APP_DISPLAY_POINT_COUNT; ++idx) {
                uint8_t element = layout->points[idx];

                if (element != NIXIE_CHANNEL_UNASSIGNED) {
                    frame.symbols[element] = NIXIE_SYMBOL_BLANK;
                }
            }
        }
    }
    if (!active || transition.keep_points) {
        prv_points(&frame, profile, now);
    }
    if (frame.blend != 0U) {
        memcpy(frame.blend_symbols, frame.symbols, sizeof(frame.blend_symbols));
        for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
            uint8_t element = layout->digits[idx];

            if (transition.mode != APP_UI_EFFECT_HYBRID || target->symbols[element] != 0U) {
                frame.symbols[element] = transition.from[element];
            }
        }
    }
    result = app_display_present(&frame);
    if (result == NIXIE_OK) {
        memcpy(transition.previous, target->symbols, sizeof(transition.previous));
        transition.view = view;
        transition.ready = true;
        *temporary = active;
    }
    return result;
}
