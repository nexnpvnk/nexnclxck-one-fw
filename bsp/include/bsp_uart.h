#ifndef BSP_UART_H
#define BSP_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Read detected a break in the byte stream and discarded queued input. */
#define BSP_UART_RX_LOST (-2)

/** \brief           Cumulative receive error counts since boot */
typedef struct {
    uint32_t overflows;   /*!< Ring writes rejected for lack of space */
    uint32_t uart_errors; /*!< UART error events */
    uint32_t dma_errors;  /*!< RX DMA errors or ambiguous buffer wraps */
} bsp_uart_rx_stats_t;

bool bsp_uart_init(void);
void bsp_uart_process(void);
bsp_uart_rx_stats_t bsp_uart_rx_stats(void);
/* On BSP_UART_RX_LOST, discard partial input and wait for a new line boundary. */
int bsp_uart_read(void* data, size_t len);

/* Foreground only, with interrupts and SysTick enabled. Blocks while feeding
 * the 64-byte TX ring (63 usable bytes) and until UART transmission completes.
 * Returns len on success, 0 for an empty write, or -1 for invalid context/input
 * or a stalled transfer. An error can follow a partially transmitted message;
 * do not blindly retry the entire message. */
int bsp_uart_write(const void* data, size_t len);

/* Platform dispatch. UART and DMA IRQs must have the same preemption priority. */
void bsp_uart_irq(void);
void bsp_uart_dma_irq(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_UART_H */
