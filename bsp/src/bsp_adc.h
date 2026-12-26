/**
 * \file            bsp_adc.h
 * \brief           Private interface for the fixed IN2 / IN1 sequence
 */

#ifndef BSP_ADC_H
#define BSP_ADC_H

#include <stdbool.h>
#include <stdint.h>

#define BSP_ADC_VDDA_MV 3300U
#define BSP_ADC_MAX     4095U

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/* HV owns TIM3. Keep it stopped until the ADC and both consumers are ready. */
bool bsp_adc_init(uint16_t hv_limit_raw);
void bsp_adc_arm(void);
bool bsp_adc_watchdog_pending(void);
/* Caller masks interrupts while invalidating both consumers. */
void bsp_adc_discard_sequence(void);

/* Called only from the shared ADC interrupt. */
void bsp_hv_adc_sample(uint16_t raw, bool watchdog, bool fresh);
void bsp_hv_ovp_hold(void);
void bsp_hv_adc_overrun(void);
void bsp_ldr_sample(uint16_t raw);
/* ADC interrupt or foreground with interrupts masked. */
void bsp_ldr_invalidate(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* BSP_ADC_H */
