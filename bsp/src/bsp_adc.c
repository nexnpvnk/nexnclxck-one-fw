/**
 * \file            bsp_adc.c
 * \brief           TIM3-triggered ADC1 sequence for HV feedback and ambient light
 */

#include "bsp_adc.h"

#include "bsp_hv.h"
#include "bsp_hw.h"
#include "bsp_time.h"

#define BSP_ADC_INIT_TIMEOUT_MS 100U
#define BSP_ADC_SAMPLE_TIME     (ADC_SMPR_SMP_2 | ADC_SMPR_SMP_0) /* 55.5 clocks: 3.96 us. */
#define BSP_ADC_CHANNELS        (ADC_CHSELR_CHSEL2 | ADC_CHSELR_CHSEL1)
#define BSP_ADC_CONFIG                                                                                                 \
    (ADC_CFGR1_EXTSEL_0 | ADC_CFGR1_EXTSEL_1 | ADC_CFGR1_EXTEN_0 | ADC_CFGR1_SCANDIR | ADC_CFGR1_WAIT)

static volatile bool discard_until_eos;

/** \brief           Configure ADC1 for IN2 first at the PWM phase, then IN1 after the IN2 read */
void bsp_adc_hw_init(void) {
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN;
    (void)RCC->APB2ENR;
    RCC->APB2RSTR |= RCC_APB2RSTR_ADC1RST;
    RCC->APB2RSTR &= ~RCC_APB2RSTR_ADC1RST;
    GPIOA->MODER |= GPIO_MODER_MODER1 | GPIO_MODER_MODER2;
    GPIOA->PUPDR &= ~(GPIO_PUPDR_PUPDR1 | GPIO_PUPDR_PUPDR2);
    ADC1->IER = 0U;
    ADC1->CFGR1 = BSP_ADC_CONFIG;
    ADC1->CFGR2 = 0U; /* Asynchronous HSI14 / 1. */
    ADC1->SMPR = BSP_ADC_SAMPLE_TIME;
    ADC1->CHSELR = BSP_ADC_CHANNELS;
    ADC1->ISR = ADC_ISR_ADRDY | ADC_ISR_EOSMP | ADC_ISR_EOC | ADC_ISR_EOS | ADC_ISR_OVR | ADC_ISR_AWD;
    NVIC_ClearPendingIRQ(ADC1_COMP_IRQn);
    NVIC_SetPriority(ADC1_COMP_IRQn, BSP_IRQ_PRIORITY_HV);
    NVIC_EnableIRQ(ADC1_COMP_IRQn);
}

/**
 * \brief           Check the board configuration, calibrate ADC1 and enable the IN2 watchdog
 * \param[in]       hv_limit_raw: Upper ADC threshold from the HV feedback divider
 * \return          True when the ADC can be armed for external triggers
 */
bool bsp_adc_init(uint16_t hv_limit_raw) {
    uint32_t start;

    /* Check only CKMODE in CFGR2: reserved bits can read back nonzero. */
    if ((RCC->APB2ENR & RCC_APB2ENR_ADC1EN) == 0U ||
        (RCC->CR2 & RCC_CR2_HSI14RDY) == 0U ||
        (ADC1->CFGR2 & ADC_CFGR2_CKMODE) != 0U ||
        ADC1->CHSELR != BSP_ADC_CHANNELS ||
        ADC1->SMPR != BSP_ADC_SAMPLE_TIME ||
        ADC1->CFGR1 != BSP_ADC_CONFIG ||
        ADC1->CR != 0U) {
        return false;
    }

    /* Calibration requires ADEN=0 and DMAEN=0. TIM3 is still stopped. */
    ADC1->IER = 0U;
    ADC1->CR |= ADC_CR_ADCAL;
    start = bsp_time_ms();
    while ((ADC1->CR & ADC_CR_ADCAL) != 0U) {
        if (bsp_time_ms() - start >= BSP_ADC_INIT_TIMEOUT_MS) {
            return false;
        }
    }

    /* Single-channel watchdog on IN2 only. A dark GL5528 can reach full scale. */
    ADC1->TR = (uint32_t)hv_limit_raw << ADC_TR1_HT1_Pos;
    ADC1->CFGR1 |= ADC_CFGR1_AWDSGL | ADC_CFGR1_AWDEN | ADC_CFGR1_AWDCH_1;

    ADC1->ISR = ADC_ISR_ADRDY;
    start = bsp_time_ms();
    /* ES0202: calibration can clear ADEN for four ADC clocks. Reassert until ready. */
    while ((ADC1->ISR & ADC_ISR_ADRDY) == 0U) {
        ADC1->CR |= ADC_CR_ADEN;
        if (bsp_time_ms() - start >= BSP_ADC_INIT_TIMEOUT_MS) {
            return false;
        }
    }
    return true;
}

/** \brief           Arm the sequence after HV initialization and before starting TIM3 */
void bsp_adc_arm(void) {
    ADC1->ISR = ADC_ISR_EOC | ADC_ISR_EOS | ADC_ISR_OVR | ADC_ISR_AWD;
    NVIC_ClearPendingIRQ(ADC1_COMP_IRQn);
    ADC1->IER = ADC_IER_EOCIE | ADC_IER_OVRIE | ADC_IER_AWDIE;
    __DMB();
    ADC1->CR |= ADC_CR_ADSTART;
}

/** \brief           Discard the partial light window and drain any conversion held by WAIT */
void bsp_adc_discard_sequence(void) {
    discard_until_eos = true;
    bsp_ldr_invalidate();
}

/**
 * \brief           Check the live IN2 watchdog flag before enabling the HV output
 * \return          True while a watchdog event awaits processing
 */
bool bsp_adc_watchdog_pending(void) {
    return (ADC1->ISR & ADC_ISR_AWD) != 0U;
}

/** \brief           Dispatch ADC1 conversions through the existing platform IRQ entry point */
void bsp_hv_adc_irq(void) {
    uint32_t flags = ADC1->ISR;
    uint32_t pending = flags & ADC1->IER;
    uint16_t raw;
    bool have_sample = (pending & ADC_ISR_EOC) != 0U;
    bool watchdog = (pending & ADC_ISR_AWD) != 0U;

    /* With WAIT, overrun is unexpected. Never use an ambiguous sample for control. */
    if ((pending & ADC_ISR_OVR) != 0U) {
        bsp_hv_adc_overrun();
        bsp_ldr_invalidate();
        ADC1->ISR = ADC_ISR_OVR | ADC_ISR_AWD | ADC_ISR_EOS | ADC_ISR_EOC;
        return;
    }

    /* Clear the captured flags before reading DR releases the next conversion. */
    ADC1->ISR = flags & (ADC_ISR_EOS | ADC_ISR_AWD);
    raw = have_sample ? (uint16_t)ADC1->DR : 0U;
    if (have_sample && (flags & ADC_ISR_EOS) == 0U) {
        /* Keep OVP active even when the conversion cannot be used for control. */
        bsp_hv_adc_sample(raw, watchdog, !discard_until_eos);
        return;
    }
    /* AWD without an IN2 result must suspend PWM without counting an HV sample. */
    if (watchdog) {
        bsp_hv_ovp_hold();
    }
    if (have_sample) {
        if (discard_until_eos) {
            discard_until_eos = false;
        } else {
            bsp_ldr_sample(raw);
        }
    }
}
