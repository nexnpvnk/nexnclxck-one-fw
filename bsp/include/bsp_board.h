#ifndef BSP_BOARD_H
#define BSP_BOARD_H

#include <stdbool.h>
#include <stdint.h>

#define BSP_BOARD_MCU_NAME "STM32F051R8T6"
#define BSP_BOARD_UID_SIZE 12U

/* Boot-only preparation of this board's GPIO, IRQs and peripheral instances.
 * Call after SystemClock_Config(), with SysTick running, before app_main().
 * RTC/UART startup failures use the firmware's Error_Handler(). */
void bsp_board_init(void);
bool bsp_board_take_power_on(void);

void bsp_board_get_uid(uint8_t uid[BSP_BOARD_UID_SIZE]);

#endif /* BSP_BOARD_H */
