/**
 * \file            bsp_settings.h
 * \brief           Single settings record in the final Flash page
 */

#ifndef BSP_SETTINGS_H
#define BSP_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/* Foreground only. Record size must be even. Stop HV and scanning before erasing. */
bool bsp_settings_read(void* data, uint16_t size);
bool bsp_settings_write(const void* data, uint16_t size);
bool bsp_settings_erase(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* BSP_SETTINGS_H */
