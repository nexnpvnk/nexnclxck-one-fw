#include "bsp_buzzer.h"

#include <stddef.h>
#include "bsp_hw.h"

#define BSP_BUZZER_TIMER_MAX_PERIOD ((uint32_t)UINT16_MAX + 1U)

_Static_assert(
    BSP_BUZZER_FREQ_MIN_HZ > 0U &&
        BSP_BUZZER_FREQ_MIN_HZ <= BSP_BUZZER_FREQ_DEFAULT_HZ &&
        BSP_BUZZER_FREQ_DEFAULT_HZ <= BSP_BUZZER_FREQ_MAX_HZ,
    "The default buzzer frequency must be within its supported range"
);
static bool initialized;
static bool enabled;
static uint32_t frequency_hz = BSP_BUZZER_FREQ_DEFAULT_HZ;
static uint8_t volume_percent = BSP_BUZZER_VOLUME_DEFAULT_PERCENT;

/**
 * \brief           Calculate the TIM16 counter rate from the active clock configuration
 * \return          Current counter rate in hertz.
 */
static uint32_t prv_timer_tick_hz(void) {
    uint32_t clock_hz = SystemCoreClock;
    uint32_t divider = (RCC->CFGR & RCC_CFGR_PPRE) >> RCC_CFGR_PPRE_Pos;

    /* STM32F0 feeds the timer with twice PCLK when APB is divided. */
    if (divider >= 4U) {
        clock_hz >>= divider - 4U;
    }

    return clock_hz / (TIM16->PSC + 1U);
}

static uint32_t prv_calculate_compare(uint32_t period) {
    if (!enabled) {
        return 0U;
    }

    /* Volume 0..100% corresponds to PWM duty 0..50%.
     * This is a drive level, not calibrated acoustic volume. */
    uint32_t max_compare = period / 2U;

    return (max_compare * volume_percent + 50U) / 100U;
}

/**
 * \brief           Program a frequency that fits TIM16 under the current clock settings
 * \param[in]       requested_hz: Requested buzzer frequency.
 * \return          `true` if a realizable period was programmed.
 */
static bool prv_configure_frequency(uint32_t requested_hz) {
    if ((RCC->APB2ENR & RCC_APB2ENR_TIM16EN) == 0U ||
        requested_hz < BSP_BUZZER_FREQ_MIN_HZ ||
        requested_hz > BSP_BUZZER_FREQ_MAX_HZ) {
        return false;
    }

    uint32_t tick_hz = prv_timer_tick_hz();
    uint32_t period = (tick_hz + requested_hz / 2U) / requested_hz;

    if (period < 2U || period > BSP_BUZZER_TIMER_MAX_PERIOD) {
        return false;
    }

    uint32_t cr1 = TIM16->CR1;

    /* Keep preloaded ARR and CCR1 changes together at the next update. */
    TIM16->CR1 = cr1 | TIM_CR1_UDIS;
    TIM16->ARR = period - 1U;
    TIM16->CCR1 = prv_calculate_compare(period);
    TIM16->CR1 = cr1;
    return true;
}

bool bsp_buzzer_init(void) {
    if (initialized) {
        return true;
    }

    if (!prv_configure_frequency(BSP_BUZZER_FREQ_DEFAULT_HZ)) {
        return false;
    }

    /* Load the initially silent PWM registers
     * before connecting TIM16_CH1. */
    TIM16->CNT = 0U;

    TIM16->EGR = TIM_EGR_UG;

    TIM16->SR = ~TIM_SR_UIF;

    TIM16->CCER |= TIM_CCER_CC1E;
    TIM16->BDTR |= TIM_BDTR_MOE;
    TIM16->CR1 |= TIM_CR1_CEN;

    frequency_hz = BSP_BUZZER_FREQ_DEFAULT_HZ;
    volume_percent = BSP_BUZZER_VOLUME_DEFAULT_PERCENT;
    enabled = false;
    initialized = true;

    return true;
}

bool bsp_buzzer_set_frequency(uint32_t requested_hz) {
    if (!initialized || !prv_configure_frequency(requested_hz)) {
        return false;
    }

    frequency_hz = requested_hz;

    return true;
}

bool bsp_buzzer_set_volume(uint8_t requested_percent) {
    if (!initialized || requested_percent > BSP_BUZZER_VOLUME_MAX_PERCENT) {
        return false;
    }

    volume_percent = requested_percent;

    uint32_t period = TIM16->ARR + 1U;

    TIM16->CCR1 = prv_calculate_compare(period);

    return true;
}

bool bsp_buzzer_set_enabled(bool requested_enabled) {
    if (!initialized) {
        return false;
    }

    enabled = requested_enabled;

    uint32_t period = TIM16->ARR + 1U;

    TIM16->CCR1 = prv_calculate_compare(period);

    return true;
}

bool bsp_buzzer_get_status(bsp_buzzer_status_t* status) {
    if (!initialized || status == NULL) {
        return false;
    }

    status->frequency_hz = frequency_hz;
    status->volume_percent = volume_percent;
    status->enabled = enabled;

    return true;
}

void bsp_buzzer_hw_init(void) {
    RCC->APB2ENR |= RCC_APB2ENR_TIM16EN;
    (void)RCC->APB2ENR;
    TIM16->CR1 = TIM_CR1_ARPE;
    TIM16->PSC = (uint32_t)BSP_TIM_US_PSC;
    TIM16->ARR = (uint32_t)BSP_TIM16_ARR;
    TIM16->RCR = 0U;
    TIM16->CCR1 = 0U;
    TIM16->CCMR1 = TIM_CCMR1_OC1PE | TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1M_2;
    TIM16->CCER = 0U;
    TIM16->BDTR = 0U;
    TIM16->EGR = TIM_EGR_UG;
    TIM16->SR = 0U;
    GPIOA->MODER = (GPIOA->MODER & ~GPIO_MODER_MODER6) | GPIO_MODER_MODER6_1;
    GPIOA->OTYPER &= ~GPIO_OTYPER_OT_6;
    GPIOA->PUPDR &= ~GPIO_PUPDR_PUPDR6;
    GPIOA->OSPEEDR &= ~GPIO_OSPEEDR_OSPEEDR6;
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~GPIO_AFRL_AFSEL6) | (5U << GPIO_AFRL_AFSEL6_Pos);
}
