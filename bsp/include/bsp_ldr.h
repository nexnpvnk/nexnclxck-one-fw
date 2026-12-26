/**
 * \file            bsp_ldr.h
 * \brief           GL5528 readings from the shared ADC sequence
 */

#ifndef BSP_LDR_H
#define BSP_LDR_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

typedef struct {
    uint16_t raw;            /* Latest PA1 conversion. */
    uint16_t mean;           /* Last complete 100-sample window. */
    uint16_t voltage_mv;     /* Nominal VDDA, derived from the mean. */
    uint16_t light_permille; /* Inverted divider ratio, not calibrated lux. */
} bsp_ldr_reading_t;

bool bsp_ldr_get(bsp_ldr_reading_t* reading);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* BSP_LDR_H */
