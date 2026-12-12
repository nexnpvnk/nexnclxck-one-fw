#include "nixie.h"

#include <stddef.h>

static nixie_status_t prv_report(nixie_issue_t* issue, nixie_status_t status, uint8_t element) {
    if (issue != NULL) {
        *issue = (nixie_issue_t){status, element};
    }
    return status;
}

static bool prv_valid_caps(const nixie_caps_t* caps) {
    return caps != NULL &&
           caps->anode_count > 0U &&
           caps->anode_count <= NIXIE_MAX_ANODES &&
           caps->cathode_count > 0U &&
           caps->cathode_count <= NIXIE_MAX_CATHODES &&
           caps->max_slot_us > 0U;
}

nixie_status_t nixie_validate_board(const nixie_board_t* board, const nixie_caps_t* caps, nixie_issue_t* issue) {
    if (!prv_valid_caps(caps) ||
        board == NULL ||
        board->elements == NULL ||
        board->element_count == 0U ||
        board->element_count > NIXIE_MAX_ELEMENTS) {
        return prv_report(issue, NIXIE_INVALID_ARGUMENT, UINT8_MAX);
    }
    uint16_t anodes = 0U;
    uint16_t fixed_anodes = 0U;
    uint16_t anode_cathodes[NIXIE_MAX_ANODES] = {0U};
    for (uint8_t element_idx = 0U; element_idx < board->element_count; ++element_idx) {
        const nixie_element_t* element = &board->elements[element_idx];
        const nixie_tube_t* tube = element->tube;
        if (tube == NULL ||
            tube->cathode_count == 0U ||
            tube->cathode_count > NIXIE_MAX_CATHODES ||
            tube->symbols == NULL ||
            tube->symbol_count == 0U ||
            tube->symbol_count > 32U) {
            return prv_report(issue, NIXIE_INVALID_TUBE, element_idx);
        }
        if (element->anode_channel >= caps->anode_count || element->cathode_channels == NULL) {
            return prv_report(issue, NIXIE_INVALID_WIRING, element_idx);
        }
        uint16_t channels = 0U;
        bool fixed_return = false;
        for (uint8_t cathode_idx = 0U; cathode_idx < tube->cathode_count; ++cathode_idx) {
            uint8_t channel = element->cathode_channels[cathode_idx];
            if (channel == NIXIE_CHANNEL_FIXED && tube->cathode_count == 1U) {
                fixed_return = true;
                continue;
            }
            if (channel >= caps->cathode_count || (channels & (1U << channel)) != 0U) {
                return prv_report(issue, NIXIE_INVALID_WIRING, element_idx);
            }
            channels |= (uint16_t)(1U << channel);
        }
        uint16_t anode = (uint16_t)(1U << element->anode_channel);
        /* Shared-anode elements are selected simultaneously. Reject cathode
         * aliases and fixed returns which would light an unselected element. */
        if ((fixed_anodes & anode) != 0U ||
            (fixed_return && (anodes & anode) != 0U) ||
            (anode_cathodes[element->anode_channel] & channels) != 0U) {
            return prv_report(issue, NIXIE_INVALID_WIRING, element_idx);
        }
        anodes |= anode;
        anode_cathodes[element->anode_channel] |= channels;
        if (fixed_return) {
            fixed_anodes |= anode;
        }
        for (uint8_t symbol_idx = 0U; symbol_idx < tube->symbol_count; ++symbol_idx) {
            const nixie_symbol_t* symbol = &tube->symbols[symbol_idx];
            if (symbol->id == NIXIE_SYMBOL_BLANK || symbol->cathode >= tube->cathode_count) {
                return prv_report(issue, NIXIE_INVALID_TUBE, element_idx);
            }
            for (uint8_t other = 0U; other < symbol_idx; ++other) {
                if (tube->symbols[other].id == symbol->id) {
                    return prv_report(issue, NIXIE_INVALID_TUBE, element_idx);
                }
            }
        }
    }
    return prv_report(issue, NIXIE_OK, UINT8_MAX);
}

/**
 * \brief           Validate wiring and pulse limits before publishing a scan plan
 * \param[in]       plan: Logical scan plan.
 * \param[in]       caps: Carrier limits.
 * \param[out]      used_anodes: Optional mask of all scheduled anodes, written on success.
 * \return          NIXIE_OK or the reason the plan cannot be published.
 */
nixie_status_t nixie_validate_plan(const nixie_plan_t* plan, const nixie_caps_t* caps, uint16_t* used_anodes) {
    if (!prv_valid_caps(caps) || plan == NULL || plan->slot_count == 0U || plan->slot_count > caps->anode_count) {
        return NIXIE_INVALID_ARGUMENT;
    }
    if (plan->timing.refresh_rate_hz == 0U ||
        plan->slot_us > caps->max_slot_us ||
        plan->slot_us <= plan->timing.blanking_time_us) {
        return NIXIE_INVALID_TIMING;
    }
    uint32_t max_on = plan->slot_us - plan->timing.blanking_time_us;
    uint16_t anodes = 0U;
    for (uint8_t slot_idx = 0U; slot_idx < plan->slot_count; ++slot_idx) {
        const nixie_slot_t* slot = &plan->slots[slot_idx];
        if (slot->anode >= caps->anode_count ||
            (anodes & (1U << slot->anode)) != 0U ||
            ((uint32_t)(slot->cathodes | slot->blend_cathodes) >> caps->cathode_count) != 0U) {
            return NIXIE_INVALID_WIRING;
        }
        anodes |= (uint16_t)(1U << slot->anode);
        if (slot->on_us > max_on) {
            return NIXIE_INVALID_TIMING;
        }
        if ((slot->lit_pulses & ~(NIXIE_PULSE_PRIMARY | NIXIE_PULSE_BLEND)) != 0U) {
            return NIXIE_INVALID_ARGUMENT;
        }
    }
    if (used_anodes != NULL) {
        *used_anodes = anodes;
    }
    return NIXIE_OK;
}

/**
 * \brief           Resolve one symbol to a carrier cathode mask
 * \param[in]       element: Element with an already validated tube and wiring.
 * \param[in]       id: Requested symbol ID or NIXIE_SYMBOL_BLANK.
 * \return          The mask, or UINT32_MAX if the requested symbol is unavailable.
 */
static uint32_t prv_symbol_mask(const nixie_element_t* element, uint8_t id) {
    const nixie_tube_t* tube = element->tube;

    if (id == NIXIE_SYMBOL_BLANK) {
        return 0U;
    }
    for (uint8_t idx = 0U; idx < tube->symbol_count; ++idx) {
        const nixie_symbol_t* symbol = &tube->symbols[idx];

        if (symbol->id == id) {
            uint8_t channel = element->cathode_channels[symbol->cathode];

            return channel == NIXIE_CHANNEL_FIXED ? 0U : 1UL << channel;
        }
    }
    return UINT32_MAX;
}

/**
 * \brief           Compile both symbol sets against a single geometry and PWM budget
 * \param[in]       board: Display elements and their carrier wiring.
 * \param[in]       timing: Full scan frequency and blanking interval.
 * \param[in]       frame: Logical symbols, dots and brightness.
 * \param[in]       caps: Carrier limits.
 * \param[out]      plan: Generated scan plan, usable only after success.
 * \param[out]      issue: Optional details for a rejected frame.
 * \return          NIXIE_OK or the reason the frame cannot be compiled.
 */
nixie_status_t nixie_compile(
    const nixie_board_t* board,
    const nixie_timing_t* timing,
    const nixie_frame_t* frame,
    const nixie_caps_t* caps,
    nixie_plan_t* plan,
    nixie_issue_t* issue
) {
    nixie_status_t result = nixie_validate_board(board, caps, issue);

    if (result != NIXIE_OK) {
        return result;
    }
    return nixie_compile_validated(board, timing, frame, caps, plan, issue);
}

/**
 * \brief           Compile dynamic frame data for an immutable, previously validated board
 * \param[in]       board: Board accepted by \ref nixie_validate_board
 * \param[in]       timing: Full scan frequency and blanking interval
 * \param[in]       frame: Logical symbols, dots and brightness
 * \param[in]       caps: Same carrier limits used for board validation
 * \param[out]      plan: Generated scan plan, usable only after success
 * \param[out]      issue: Optional details for a rejected frame
 * \return          \ref NIXIE_OK or the reason the frame cannot be compiled
 */
nixie_status_t nixie_compile_validated(
    const nixie_board_t* board,
    const nixie_timing_t* timing,
    const nixie_frame_t* frame,
    const nixie_caps_t* caps,
    nixie_plan_t* plan,
    nixie_issue_t* issue
) {
    uint8_t anode_slots[NIXIE_MAX_ANODES] = {0U};

    if (board == NULL ||
        caps == NULL ||
        timing == NULL ||
        frame == NULL ||
        frame->symbols == NULL ||
        plan == NULL ||
        frame->brightness_pm > NIXIE_BRIGHTNESS_MAX) {
        return prv_report(issue, NIXIE_INVALID_ARGUMENT, UINT8_MAX);
    }
    if (((uint32_t)frame->dot_elements >> board->element_count) != 0U) {
        return prv_report(issue, NIXIE_INVALID_ARGUMENT, UINT8_MAX);
    }
    plan->timing = *timing;
    plan->slot_count = 0U;
    /* Slot numbers are one-based. Zero means the anode has no slot yet.
     * Reserve anodes and combine their selected cathodes in one board pass.
     * Dark elements still reserve the slot, preserving the scan period. */
    for (uint8_t element_idx = 0U; element_idx < board->element_count; ++element_idx) {
        const nixie_element_t* element = &board->elements[element_idx];
        nixie_slot_t* slot;
        uint32_t mask;
        uint32_t dot_mask;
        uint8_t anode = element->anode_channel;
        uint8_t slot_number = anode_slots[anode];
        uint8_t symbol = frame->symbols[element_idx];
        bool dot = (frame->dot_elements & (1U << element_idx)) != 0U;

        if (slot_number == 0U) {
            if (frame->anode_brightness_pm[anode] > NIXIE_BRIGHTNESS_MAX) {
                return prv_report(issue, NIXIE_INVALID_ARGUMENT, element_idx);
            }
            plan->slots[plan->slot_count++] = (nixie_slot_t){.anode = anode};
            slot_number = plan->slot_count;
            anode_slots[anode] = slot_number;
        }
        slot = &plan->slots[slot_number - 1U];
        dot_mask = dot ? prv_symbol_mask(element, NIXIE_SYMBOL_DOT) : 0U;
        mask = prv_symbol_mask(element, symbol) | dot_mask;
        if (mask > UINT16_MAX) {
            return prv_report(issue, NIXIE_INVALID_SYMBOL, element_idx);
        }
        if (symbol != NIXIE_SYMBOL_BLANK || dot) {
            slot->cathodes |= (uint16_t)mask;
            slot->lit_pulses |= NIXIE_PULSE_PRIMARY;
        }
        if (frame->blend_symbols != NULL) {
            uint8_t alternate = frame->blend_symbols[element_idx];

            if (alternate != symbol) {
                mask = prv_symbol_mask(element, alternate) | dot_mask;
                if (mask > UINT16_MAX) {
                    return prv_report(issue, NIXIE_INVALID_SYMBOL, element_idx);
                }
            }
            if (alternate != NIXIE_SYMBOL_BLANK || dot) {
                slot->blend_cathodes |= (uint16_t)mask;
                slot->lit_pulses |= NIXIE_PULSE_BLEND;
            }
        }
    }
    uint32_t rate = (uint32_t)timing->refresh_rate_hz * plan->slot_count;
    if (rate == 0U) {
        return prv_report(issue, NIXIE_INVALID_TIMING, UINT8_MAX);
    }
    uint32_t slot_us = (1000000UL + rate / 2U) / rate;
    if (slot_us > caps->max_slot_us || slot_us <= timing->blanking_time_us) {
        return prv_report(issue, NIXIE_INVALID_TIMING, UINT8_MAX);
    }
    plan->slot_us = (uint16_t)slot_us;
    uint32_t budget = slot_us - timing->blanking_time_us;
    for (uint8_t slot_idx = 0U; slot_idx < plan->slot_count; ++slot_idx) {
        nixie_slot_t* slot = &plan->slots[slot_idx];
        if (slot->lit_pulses != 0U) {
            uint32_t brightness =
                ((uint32_t)frame->brightness_pm * frame->anode_brightness_pm[slot->anode] + NIXIE_BRIGHTNESS_MAX / 2U) /
                NIXIE_BRIGHTNESS_MAX;
            /* All selected cathodes share the anode PWM. A pulse quantized to
             * zero stays dark without removing the slot from the scan. */
            slot->on_us = (uint16_t)((budget * brightness + NIXIE_BRIGHTNESS_MAX / 2U) / NIXIE_BRIGHTNESS_MAX);
        }
    }
    return prv_report(issue, NIXIE_OK, UINT8_MAX);
}

const char* nixie_status_name(nixie_status_t status) {
    switch (status) {
        case NIXIE_OK:
            return "OK";
        case NIXIE_INVALID_ARGUMENT:
            return "invalid argument";
        case NIXIE_INVALID_TUBE:
            return "invalid tube description";
        case NIXIE_INVALID_WIRING:
            return "invalid/unassigned wiring";
        case NIXIE_INVALID_SYMBOL:
            return "unsupported symbol";
        case NIXIE_INVALID_TIMING:
            return "invalid refresh rate/blanking time";
        case NIXIE_BUSY:
            return "pending frame busy";
        case NIXIE_NOT_READY:
            return "backend not ready";
        default:
            return "unknown error";
    }
}
