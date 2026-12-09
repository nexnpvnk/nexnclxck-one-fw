#include "bsp_nixie.h"

#include "bsp_hw.h"
#include "bsp_pins.h"

#include <stddef.h>

typedef struct {
    GPIO_TypeDef* port;
    uint32_t pin;
} pin_t;

static const pin_t anodes[] = {BSP_NIXIE_ANODE_BINDINGS};
static const pin_t cathodes[] = {BSP_NIXIE_CATHODE_BINDINGS};

enum {
    ANODE_COUNT = sizeof(anodes) / sizeof(anodes[0]),
    CATHODE_COUNT = sizeof(cathodes) / sizeof(cathodes[0]),
    MAX_PULSES_PER_ANODE = 2U,
    BLEND_MIN_BLANK_US = 600U,
};

static const nixie_caps_t caps = {
    .anode_count = ANODE_COUNT,
    .cathode_count = CATHODE_COUNT,
    .max_slot_us = UINT16_MAX,
};

_Static_assert(ANODE_COUNT == 8U, "Carrier has eight anodes");
_Static_assert(CATHODE_COUNT == 16U, "Carrier has sixteen cathodes");

typedef struct {
    uint32_t cathode_b;
    uint32_t cathode_c;
    const pin_t* anode;
    uint16_t off_us;
    uint16_t on_us;
} hw_slot_t;

typedef struct {
    uint16_t rtc_slots; /* Lit slots gated by PC13; dark slots keep their time. */
    uint8_t slot_count;
    hw_slot_t slots[ANODE_COUNT * MAX_PULSES_PER_ANODE];
} hw_plan_t;

/* Only IRQ reads the active plan. Foreground writes the other one exclusively,
 * then publishes its index in a short interrupt-masked section. */
static hw_plan_t plans[2];
static volatile uint8_t active;
static volatile bool pending;
static volatile bool have_plan;
static volatile bool prepared;
static volatile bool initialized;
static volatile bool running;
static volatile bool rtc_phase_on;
static volatile bool shutdown_latched;
static uint8_t slot_index;
/* The next compare either starts a pulse or advances past an on/dark slot. */
static bool waiting_for_on;

static void prv_scan_anodes_off(void) {
    GPIOA->BSRR = BSP_NIXIE_ANODE_A_MASK << 16U;
    GPIOB->BSRR = BSP_NIXIE_ANODE_B_MASK << 16U;
    GPIOC->BSRR = BSP_NIXIE_ANODE_C_MASK << 16U;
    __DSB();
}

/* Called with IRQs masked. Switch off the anodes before clearing the cathode outputs. */
static void prv_all_outputs_off(void) {
    prv_scan_anodes_off();
    GPIOB->BSRR = BSP_NIXIE_CATHODE_B_MASK << 16U;
    GPIOC->BSRR = BSP_NIXIE_CATHODE_C_MASK << 16U;
    __DSB();
}

/* One RTC phase per complete frame; no foreground blink timer or EXTI needed. */
static void prv_sample_rtc_phase(void) {
    rtc_phase_on = (BSP_RTC_LED_PORT->IDR & BSP_RTC_LED_PIN) == 0U;
}

static void prv_timer_stop(void) {
    TIM1->DIER = 0U;
    TIM1->CR1 &= ~TIM_CR1_CEN;
    TIM1->SR = 0U;
    NVIC_ClearPendingIRQ(TIM1_CC_IRQn);
}

/* IRQs are masked by the caller. Free-running TIM1, modulo 16 bits; every
 * nonzero phase fits 65535 us. Deadlines follow the actual GPIO transition,
 * never an old slot boundary. A late start cannot truncate the on pulse. */
static void prv_arm_phase(uint16_t duration_us) {
    uint16_t start = (uint16_t)TIM1->CNT;
    TIM1->CCR1 = (uint16_t)(start + duration_us);
    TIM1->SR = ~TIM_SR_CC1IF;
    TIM1->DIER = TIM_DIER_CC1IE;
    /* Preserve arbitrarily short nonzero pulses: if programming consumed the
     * interval, request the transition now rather than wait a whole wrap. */
    if ((uint16_t)((uint16_t)TIM1->CNT - start) >= duration_us) {
        TIM1->EGR = TIM_EGR_CC1G;
    }
}

static void prv_illuminate_slot(void) {
    const hw_slot_t* slot = &plans[active].slots[slot_index];
    GPIOB->BSRR = slot->cathode_b;
    GPIOC->BSRR = slot->cathode_c;
    __DSB();
    slot->anode->port->BSRR = slot->anode->pin;
    __DSB();
    waiting_for_on = false;
    prv_arm_phase(slot->on_us);
}

/* Anodes are off before every phase. RTC-gated pulses keep their full duration. */
static void prv_begin_slot(void) {
    const hw_plan_t* plan = &plans[active];
    const hw_slot_t* slot = &plan->slots[slot_index];
    if (slot->on_us == 0U || ((plan->rtc_slots & (1U << slot_index)) != 0U && !rtc_phase_on)) {
        waiting_for_on = false;
        prv_arm_phase(slot->off_us + slot->on_us);
    } else if (slot->off_us == 0U) {
        prv_illuminate_slot();
    } else {
        waiting_for_on = true;
        prv_arm_phase(slot->off_us);
    }
}

static void prv_timer_start(void) {
    prv_timer_stop();
    prv_all_outputs_off();
    slot_index = 0U;
    prv_sample_rtc_phase();
    running = true;
    TIM1->CNT = 0U;
    TIM1->SR = 0U;
    TIM1->CR1 |= TIM_CR1_CEN;
    prv_begin_slot();
}

void bsp_nixie_hw_init(void) {
    RCC->APB2ENR |= RCC_APB2ENR_TIM1EN;
    (void)RCC->APB2ENR;
    RCC->APB2RSTR |= RCC_APB2RSTR_TIM1RST;
    RCC->APB2RSTR &= ~RCC_APB2RSTR_TIM1RST;
    TIM1->CR1 = 0U;
    TIM1->CR2 = 0U;
    TIM1->SMCR = 0U;
    TIM1->DIER = 0U;
    TIM1->PSC = (uint32_t)BSP_TIM_US_PSC;
    TIM1->ARR = UINT16_MAX;
    TIM1->RCR = 0U;
    TIM1->CCMR1 = 0U;
    TIM1->CCMR2 = 0U;
    TIM1->CCER = 0U;
    TIM1->BDTR = 0U;
    TIM1->EGR = TIM_EGR_UG;
    TIM1->SR = 0U;
    NVIC_ClearPendingIRQ(TIM1_CC_IRQn);
    NVIC_SetPriority(TIM1_CC_IRQn, BSP_IRQ_PRIORITY_REALTIME);
    NVIC_EnableIRQ(TIM1_CC_IRQn);
    prepared = true;
}

bool bsp_nixie_init(void) {
    if (!prepared ||
        shutdown_latched ||
        (RCC->APB2ENR & RCC_APB2ENR_TIM1EN) == 0U ||
        TIM1->PSC != BSP_TIM_US_PSC ||
        TIM1->ARR != UINT16_MAX) {
        return false;
    }
    initialized = true;
    return true;
}

const nixie_caps_t* bsp_nixie_caps(void) {
    return &caps;
}

/**
 * \brief           Append one precomputed GPIO pulse to the offline hardware plan
 * \param[in,out]   target: Inactive plan with room for this pulse.
 * \param[in]       anode: Logical anode channel.
 * \param[in]       cathode_mask: Logical cathodes to enable.
 * \param[in]       off_us: Pause before selecting the cathodes.
 * \param[in]       on_us: Time with the anode energized.
 * \param[in]       rtc_anodes: Anodes gated by the RTC.
 */
static void prv_append_slot(
    hw_plan_t* target,
    uint8_t anode,
    uint16_t cathode_mask,
    uint16_t off_us,
    uint16_t on_us,
    uint16_t rtc_anodes
) {
    uint8_t index = target->slot_count++;
    hw_slot_t* slot = &target->slots[index];
    uint32_t gpio_b_set = 0U;
    uint32_t gpio_c_set = 0U;

    for (uint8_t channel = 0U; channel < caps.cathode_count; ++channel) {
        if ((cathode_mask & (1U << channel)) != 0U) {
            if (cathodes[channel].port == GPIOB) {
                gpio_b_set |= cathodes[channel].pin;
            } else {
                gpio_c_set |= cathodes[channel].pin;
            }
        }
    }
    slot->cathode_b = gpio_b_set | ((BSP_NIXIE_CATHODE_B_MASK & ~gpio_b_set) << 16U);
    slot->cathode_c = gpio_c_set | ((BSP_NIXIE_CATHODE_C_MASK & ~gpio_c_set) << 16U);
    slot->anode = &anodes[anode];
    slot->off_us = off_us;
    slot->on_us = on_us;
    if (on_us != 0U && (rtc_anodes & (1U << anode)) != 0U) {
        target->rtc_slots |= (uint16_t)(1U << index);
    }
}

nixie_status_t bsp_nixie_present(const nixie_plan_t* plan, uint8_t blend, uint16_t rtc_anodes) {
    uint16_t anode_mask;

    if (__get_IPSR() != 0U || __get_PRIMASK() != 0U || !initialized || shutdown_latched) {
        return NIXIE_NOT_READY;
    }
    nixie_status_t result = nixie_validate_plan(plan, &caps, &anode_mask);
    if (result != NIXIE_OK) {
        return result;
    }
    if ((rtc_anodes & ~anode_mask) != 0U) {
        return NIXIE_INVALID_WIRING;
    }
    uint32_t key = __get_PRIMASK();
    __disable_irq();
    bool busy = pending;
    uint8_t next = active ^ 1U;
    __set_PRIMASK(key);
    if (busy) {
        return NIXIE_BUSY;
    }
    hw_plan_t* target = &plans[next];
    uint16_t blend_blank_us = plan->timing.blanking_time_us;
    if (blend_blank_us < BLEND_MIN_BLANK_US) {
        blend_blank_us = BLEND_MIN_BLANK_US;
    }
    target->slot_count = 0U;
    target->rtc_slots = 0U;
    for (uint8_t slot_idx = 0U; slot_idx < plan->slot_count; ++slot_idx) {
        const nixie_slot_t* source = &plan->slots[slot_idx];
        uint16_t cathode_mask = source->cathodes;
        uint16_t blend_us = 0U;
        uint16_t on_us;

        if (blend != 0U) {
            blend_us = ((uint32_t)source->on_us * blend + UINT8_MAX / 2U) / UINT8_MAX;
        }
        /* With an odd denominator the two rounded shares sum to the original budget. */
        on_us = (source->lit_pulses & NIXIE_PULSE_PRIMARY) != 0U ? source->on_us - blend_us : 0U;
        if ((source->lit_pulses & NIXIE_PULSE_BLEND) == 0U) {
            blend_us = 0U;
        }
        if (blend_us != 0U && (on_us == 0U || cathode_mask == source->blend_cathodes)) {
            cathode_mask = source->blend_cathodes;
            on_us += blend_us;
            blend_us = 0U;
        }
        /* Distribute the original PWM budget. Only the second pulse needs extra time. */
        prv_append_slot(target, source->anode, cathode_mask, plan->slot_us - on_us - blend_us, on_us, rtc_anodes);
        if (blend_us != 0U) {
            if (blend_us > UINT16_MAX - blend_blank_us) {
                return NIXIE_INVALID_TIMING;
            }
            prv_append_slot(target, source->anode, source->blend_cathodes, blend_blank_us, blend_us, rtc_anodes);
        }
    }
    key = __get_PRIMASK();
    __disable_irq();
    if (shutdown_latched) {
        __set_PRIMASK(key);
        return NIXIE_NOT_READY;
    }
    __DMB();
    if (running) {
        pending = true;
    } else {
        active = next;
        have_plan = true;
    }
    __set_PRIMASK(key);
    return NIXIE_OK;
}

bool bsp_nixie_set_enabled(bool enabled) {
    uint32_t key = __get_PRIMASK();
    __disable_irq();
    if (!enabled) {
        if (prepared) {
            prv_timer_stop();
            prv_all_outputs_off();
        }
        running = false;
        if (pending) {
            active ^= 1U;
            pending = false;
            have_plan = true;
        }
    } else if (!initialized || !have_plan || shutdown_latched) {
        __set_PRIMASK(key);
        return false;
    } else {
        if (!running) {
            prv_timer_start();
        }
    }
    __set_PRIMASK(key);
    return true;
}

void bsp_nixie_shutdown(void) {
    uint32_t key = __get_PRIMASK();
    __disable_irq();
    shutdown_latched = true;
    running = false;
    pending = false;
    if ((RCC->APB2ENR & RCC_APB2ENR_TIM1EN) != 0U) {
        prv_timer_stop();
    }
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN | RCC_AHBENR_GPIOCEN;
    (void)RCC->AHBENR;
    prv_all_outputs_off();
    __set_PRIMASK(key);
}

bool bsp_nixie_get_status(bsp_nixie_status_t* status) {
    if (status == NULL || !initialized) {
        return false;
    }
    uint32_t key = __get_PRIMASK();
    __disable_irq();
    const hw_plan_t* plan = &plans[active];
    *status = (bsp_nixie_status_t){
        .running = running,
        .separators_on = running && rtc_phase_on && plan->rtc_slots != 0U,
    };
    __set_PRIMASK(key);
    return true;
}

void bsp_nixie_timer_irq(void) {
    if ((TIM1->SR & TIM1->DIER & TIM_SR_CC1IF) == 0U) {
        return;
    }
    uint32_t key = __get_PRIMASK();
    __disable_irq();
    TIM1->DIER = 0U;
    TIM1->SR = ~TIM_SR_CC1IF;
    if (!running || shutdown_latched) {
        prv_scan_anodes_off();
        __set_PRIMASK(key);
        return;
    }
    if (waiting_for_on) {
        prv_illuminate_slot();
    } else {
        /* End the pulse before frame bookkeeping. */
        prv_scan_anodes_off();
        ++slot_index;
        if (slot_index == plans[active].slot_count) {
            slot_index = 0U;
            if (pending) {
                active ^= 1U;
                __DMB();
                pending = false;
            }
            prv_sample_rtc_phase();
        }
        prv_begin_slot();
    }
    __set_PRIMASK(key);
}
