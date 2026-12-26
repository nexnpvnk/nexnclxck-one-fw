#include "app_display.h"

#include "bsp_nixie.h"
#include "display_profile.h"

#include <stddef.h>
#include <string.h>

/* At 1% and full anode gain, 50 us is the first budget that rounds to a 1 us pulse. */
#define DISPLAY_MIN_ON_BUDGET_US 50U

typedef struct {
    nixie_timing_t timing;
    uint16_t brightness_pm;
} display_parameters_t;

static display_parameters_t parameters;
static app_display_frame_t current_frame;
static nixie_plan_t scratch_plan;
static nixie_issue_t last_issue = {NIXIE_NOT_READY, UINT8_MAX};
static bool initialized;
static bool enabled;

/**
 * \brief           Apply the frame ceiling to the selected display level
 * \param[in]       brightness_pm: User or temporary profile level in permille
 * \param[in]       dimming_pm: Validated reduction of the full-scale ceiling
 * \return          Global brightness before individual anode gains and fades
 */
static uint16_t prv_effective_brightness(uint16_t brightness_pm, uint16_t dimming_pm) {
    uint16_t limit = NIXIE_BRIGHTNESS_MAX - dimming_pm;

    return brightness_pm < limit ? brightness_pm : limit;
}

/**
 * \brief           Compile logical content with the requested output parameters
 * \param[in]       candidate: User brightness and timing
 * \param[in]       content: Logical display frame
 * \param[in]       use_profile_output: Select startup brightness and timing for temporary controls
 * \return          Scan compilation result
 */
static nixie_status_t prv_compile_configuration(
    const display_parameters_t* candidate,
    const app_display_frame_t* content,
    bool use_profile_output
) {
    const app_display_profile_t* profile = &display_default_profile;
    const nixie_caps_t* caps = bsp_nixie_caps();
    const nixie_timing_t* timing = use_profile_output ? &profile->timing : &candidate->timing;
    nixie_frame_t frame;
    nixie_status_t result;
    const uint32_t gain_scale = (uint32_t)UINT8_MAX * UINT8_MAX;

    if (((uint32_t)content->blink_elements >> profile->board.element_count) != 0U) {
        last_issue = (nixie_issue_t){NIXIE_INVALID_ARGUMENT, UINT8_MAX};
        return last_issue.status;
    }
    if (timing->refresh_rate_hz < APP_DISPLAY_REFRESH_RATE_MIN_HZ ||
        timing->refresh_rate_hz > APP_DISPLAY_REFRESH_RATE_MAX_HZ) {
        last_issue = (nixie_issue_t){NIXIE_INVALID_TIMING, UINT8_MAX};
        return last_issue.status;
    }
    frame.symbols = content->symbols;
    frame.blend_symbols = content->blend != 0U ? content->blend_symbols : NULL;
    frame.brightness_pm = use_profile_output ? profile->brightness_pm : candidate->brightness_pm;
    if (content->dimming_pm > NIXIE_BRIGHTNESS_MAX || frame.brightness_pm > NIXIE_BRIGHTNESS_MAX) {
        last_issue = (nixie_issue_t){NIXIE_INVALID_ARGUMENT, UINT8_MAX};
        return last_issue.status;
    }
    frame.brightness_pm = prv_effective_brightness(frame.brightness_pm, content->dimming_pm);
    frame.dot_elements = content->dot_elements;
    for (uint8_t idx = 0U; idx < caps->anode_count; ++idx) {
        uint32_t attenuation = content->attenuation[idx];
        uint32_t gain;

        if (attenuation == 0U) {
            frame.anode_brightness_pm[idx] = profile->anode_brightness_pm[idx];
            continue;
        }
        /* Ease away from full brightness while preserving exact blanking. */
        gain = gain_scale - attenuation * attenuation;

        frame.anode_brightness_pm[idx] =
            (uint16_t)(((uint32_t)profile->anode_brightness_pm[idx] * gain + gain_scale / 2U) / gain_scale);
    }
    result = nixie_compile_validated(&profile->board, timing, &frame, caps, &scratch_plan, &last_issue);
    /* Validate the slot even for a blank startup frame or a fully faded digit. */
    if (result == NIXIE_OK && scratch_plan.slot_us < timing->blanking_time_us + DISPLAY_MIN_ON_BUDGET_US) {
        last_issue = (nixie_issue_t){NIXIE_INVALID_TIMING, UINT8_MAX};
        return last_issue.status;
    }
    return result;
}

/**
 * \brief           Publish compiled content and remember the accepted frame
 * \param[in]       candidate: User brightness and timing
 * \param[in]       content: Logical display frame
 * \return          Scan compilation or publication result
 */
static nixie_status_t prv_publish_configuration(
    const display_parameters_t* candidate,
    const app_display_frame_t* content
) {
    const app_display_profile_t* profile = &display_default_profile;
    nixie_status_t result = prv_compile_configuration(candidate, content, content->use_profile_output);

    if (result == NIXIE_OK) {
        uint16_t rtc_anodes = 0U;
        for (uint8_t element_idx = 0U; element_idx < content->element_count; ++element_idx) {
            if ((content->blink_elements & (1U << element_idx)) != 0U) {
                rtc_anodes |= (uint16_t)(1U << profile->board.elements[element_idx].anode_channel);
            }
        }
        result = bsp_nixie_present(&scratch_plan, content->blend, rtc_anodes);
        last_issue.status = result;
    }
    if (result == NIXIE_OK) {
        current_frame = *content;
    }
    return result;
}

/**
 * \brief           Validate the fixed panel and publish a blank initial frame
 * \return          True when the display is ready to accept logical frames
 */
bool app_display_init(void) {
    const display_parameters_t defaults = {
        .timing = display_default_profile.timing,
        .brightness_pm = display_default_profile.brightness_pm,
    };
    app_display_frame_t blank = {.element_count = display_default_profile.board.element_count};

    if (initialized) {
        return true;
    }
    if (!bsp_nixie_init()) {
        last_issue = (nixie_issue_t){NIXIE_NOT_READY, UINT8_MAX};
        return false;
    }
    /* The board descriptors and carrier capabilities never change after startup. */
    if (nixie_validate_board(&display_default_profile.board, bsp_nixie_caps(), &last_issue) != NIXIE_OK) {
        return false;
    }
    memset(blank.symbols, NIXIE_SYMBOL_BLANK, sizeof(blank.symbols));
    if (prv_publish_configuration(&defaults, &blank) != NIXIE_OK) {
        return false;
    }
    parameters = defaults;
    initialized = true;
    return true;
}

const app_display_profile_t* app_display_profile(void) {
    return &display_default_profile;
}

nixie_status_t app_display_present(const app_display_frame_t* frame) {
    if (!initialized) {
        return NIXIE_NOT_READY;
    }
    if (frame == NULL || frame->element_count != display_default_profile.board.element_count) {
        last_issue = (nixie_issue_t){NIXIE_INVALID_ARGUMENT, UINT8_MAX};
        return last_issue.status;
    }
    /* Cache only accepted content. BUSY leaves it unchanged so the UI can retry. */
    if (frame->use_profile_output == current_frame.use_profile_output &&
        frame->dimming_pm == current_frame.dimming_pm &&
        frame->dot_elements == current_frame.dot_elements &&
        frame->blink_elements == current_frame.blink_elements &&
        frame->blend == current_frame.blend &&
        (frame->blend == 0U || memcmp(frame->blend_symbols, current_frame.blend_symbols, frame->element_count) == 0) &&
        memcmp(frame->symbols, current_frame.symbols, frame->element_count) == 0 &&
        memcmp(frame->attenuation, current_frame.attenuation, sizeof(frame->attenuation)) == 0) {
        return NIXIE_OK;
    }
    return prv_publish_configuration(&parameters, frame);
}

nixie_status_t app_display_set_parameters(uint16_t brightness_pm, uint16_t refresh_rate_hz, uint16_t blanking_time_us) {
    display_parameters_t candidate = {
        .timing = {.refresh_rate_hz = refresh_rate_hz, .blanking_time_us = blanking_time_us},
        .brightness_pm = brightness_pm,
    };
    nixie_status_t result;

    if (!initialized) {
        return NIXIE_NOT_READY;
    }

    /* A settings frame keeps its readable output while the edited parameters are validated. */
    result = current_frame.use_profile_output ? prv_compile_configuration(&candidate, &current_frame, false)
                                              : prv_publish_configuration(&candidate, &current_frame);
    if (result == NIXIE_OK) {
        parameters = candidate;
    }
    return result;
}

/**
 * \brief           Read the configured user level and the level of the last accepted frame
 * \param[out]      status: Display settings and scan status
 * \return          True when the display and scanner are ready to report status
 */
bool app_display_get_status(app_display_status_t* status) {
    bsp_nixie_status_t hardware;
    uint16_t level;

    if (status == NULL || !initialized || !bsp_nixie_get_status(&hardware)) {
        return false;
    }
    level = current_frame.use_profile_output ? display_default_profile.brightness_pm : parameters.brightness_pm;
    *status = (app_display_status_t){
        .brightness_pm = parameters.brightness_pm,
        .effective_brightness_pm = hardware.running ? prv_effective_brightness(level, current_frame.dimming_pm) : 0U,
        .refresh_rate_hz = parameters.timing.refresh_rate_hz,
        .blanking_time_us = parameters.timing.blanking_time_us,
        .running = hardware.running,
        .separators_on = hardware.separators_on,
    };
    return true;
}

nixie_issue_t app_display_last_issue(void) {
    return last_issue;
}

bool app_display_process(bool power_ready) {
    if (!initialized) {
        return false;
    }
    if (power_ready != enabled && bsp_nixie_set_enabled(power_ready)) {
        enabled = power_ready;
    }
    return enabled;
}
