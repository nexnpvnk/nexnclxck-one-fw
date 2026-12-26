/**
 * \file            bsp_ldr.c
 * \brief           GL5528 sampling window and relative ambient light
 */

#include "bsp_ldr.h"

#include <stddef.h>

#include "bsp_adc.h"
#include "bsp_hw.h"
#include "bsp_time.h"

#define BSP_LDR_WINDOW            100U
#define BSP_LDR_SAMPLE_TIMEOUT_MS 10U
#define BSP_LDR_MAX_AGE_MS        150U

/* Only the ADC IRQ writes these fields. Keep the published window separate
 * from the accumulator so the foreground never sees a partial average. */
static struct {
    uint32_t sum;
    volatile uint32_t window_sum;
    volatile uint32_t window_ms;
    volatile uint32_t sample_ms;
    volatile uint16_t raw;
    uint8_t count;
    volatile bool ready;
} ldr;

/** \brief           Discard both the completed and partial windows after a gap or overrun */
void bsp_ldr_invalidate(void) {
    ldr.ready = false;
    ldr.count = 0U;
    ldr.sum = 0U;
}

/**
 * \brief           Accumulate approximately 100 ms of PA1 samples without division in the IRQ
 * \param[in]       raw: IN1 conversion at the end of the sequence
 */
void bsp_ldr_sample(uint16_t raw) {
    uint32_t now = bsp_time_ms();

    if (now - ldr.sample_ms > BSP_LDR_SAMPLE_TIMEOUT_MS) {
        bsp_ldr_invalidate();
    }
    ldr.raw = raw;
    ldr.sample_ms = now;
    ldr.sum += raw;
    if (++ldr.count == BSP_LDR_WINDOW) {
        ldr.window_sum = ldr.sum;
        ldr.window_ms = now;
        ldr.ready = true;
        ldr.count = 0U;
        ldr.sum = 0U;
    }
}

/**
 * \brief           Read the GL5528 divider without touching the ADC or its trigger
 * \param[out]      reading: Latest raw code and statistics for the last complete window
 * \return          True when a complete window and fresh samples are available
 */
bool bsp_ldr_get(bsp_ldr_reading_t* reading) {
    uint32_t primask;
    uint32_t now;
    uint32_t sum;
    uint32_t mean;
    uint16_t raw;

    if (reading == NULL) {
        return false;
    }
    primask = __get_PRIMASK();
    __disable_irq();
    now = bsp_time_ms();
    if (!ldr.ready || now - ldr.sample_ms > BSP_LDR_SAMPLE_TIMEOUT_MS || now - ldr.window_ms > BSP_LDR_MAX_AGE_MS) {
        __set_PRIMASK(primask);
        return false;
    }
    raw = ldr.raw;
    sum = ldr.window_sum;
    __set_PRIMASK(primask);

    mean = (sum + BSP_LDR_WINDOW / 2U) / BSP_LDR_WINDOW;
    reading->raw = raw;
    reading->mean = (uint16_t)mean;
    reading->voltage_mv = (uint16_t)((mean * BSP_ADC_VDDA_MV + BSP_ADC_MAX / 2U) / BSP_ADC_MAX);
    /* The GL5528 is the low side of the divider. More light means less voltage. */
    reading->light_permille = (uint16_t)(((BSP_ADC_MAX - mean) * 1000U + BSP_ADC_MAX / 2U) / BSP_ADC_MAX);
    return true;
}
