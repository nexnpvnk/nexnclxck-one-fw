
#include "bsp_ws2812.h"

#include "bsp_board_config.h"
#include "bsp_hw.h"
#include "bsp_time.h"

#include <string.h>

#define WS2812_WORDS_PER_LED (24U * BSP_BOARD_WS2812_SYMBOLS_PER_BIT)
#define WS2812_LEDS_PER_HALF 1U
#define WS2812_HALF_WORDS    (WS2812_WORDS_PER_LED * WS2812_LEDS_PER_HALF)
#define WS2812_BUFFER_WORDS  (WS2812_HALF_WORDS * 2U)

/* Two millisecond ticks guarantee more than 1 ms LOW
 * even if the completion timestamp is taken just before SysTick.
 * This exceeds the reset time of conventional WS2812 variants. */
#define WS2812_LATCH_MS      2U

/* Maximum frame duration, rounded up, plus interrupt-latency margin. */
#define WS2812_TIMEOUT_MS                                                                                              \
    ((BSP_WS2812_MAX_LEDS * 24UL * 1000UL + BSP_BOARD_WS2812_BIT_RATE_HZ - 1UL) / BSP_BOARD_WS2812_BIT_RATE_HZ + 5UL)

_Static_assert(BSP_BOARD_WS2812_SYMBOLS_PER_BIT == 3U, "The BSRR encoder emits three symbols per bit");
_Static_assert(
    WS2812_LEDS_PER_HALF > 0U && WS2812_LEDS_PER_HALF <= UINT8_MAX && WS2812_BUFFER_WORDS <= DMA_CNDTR_NDT,
    "The circular buffer must have nonempty halves and fit DMA CNDTR"
);
_Static_assert(
    BSP_WS2812_MAX_LEDS > 0U && BSP_WS2812_MAX_LEDS <= UINT8_MAX,
    "The frame length must fit the LED counters"
);

static uint32_t dma_buffer[WS2812_BUFFER_WORDS];
static bsp_ws2812_rgb_t frame[BSP_WS2812_MAX_LEDS];

static bool initialized;
static volatile bool busy;
static volatile bool latch_pending;

static volatile uint32_t finished_ms;
static uint32_t started_ms;

static volatile uint32_t failed_count;

static uint8_t frame_count;
static uint8_t next_led;
static uint8_t completed_halves;
static uint8_t required_halves;

static uint32_t* prv_encode_byte(uint32_t* output, uint8_t value) {
    for (uint8_t bit = 0U; bit < 8U; ++bit) {
        bool one = (value & (0x80U >> bit)) != 0U;

        *output++ = GPIO_BSRR_BS_2;
        *output++ = one ? 0U : GPIO_BSRR_BR_2;
        *output++ = one ? GPIO_BSRR_BR_2 : 0U;
    }

    return output;
}

static void prv_fill_half(uint32_t* output) {
    for (uint8_t led_idx = 0U; led_idx < WS2812_LEDS_PER_HALF; ++led_idx) {
        if (next_led < frame_count) {
            const bsp_ws2812_rgb_t* color = &frame[next_led++];

            /* WS2812 transmits GRB, most significant bit first. */
            output = prv_encode_byte(output, color->g);
            output = prv_encode_byte(output, color->r);
            output = prv_encode_byte(output, color->b);
        } else {
            /* Inactive DMA data must never raise PD2.
             * This also protects the circular wrap at frame end. */
            for (uint32_t word_idx = 0U; word_idx < WS2812_WORDS_PER_LED; ++word_idx) {
                *output++ = GPIO_BSRR_BR_2;
            }
        }
    }
}

static void prv_stop_transfer(bool failed) {
    TIM2->DIER &= ~TIM_DIER_CC3DE;
    TIM2->CR1 &= ~TIM_CR1_CEN;
    TIM2->CCER &= ~TIM_CCER_CC3E;
    DMA1_Channel1->CCR &= ~DMA_CCR_EN;
    (void)DMA1_Channel1->CCR;
    __DSB();
    /* ES0202: disable the channel first and clear individual flags, not GIF. */
    DMA1->IFCR = DMA_IFCR_CTCIF1 | DMA_IFCR_CHTIF1 | DMA_IFCR_CTEIF1;

    /* Force LOW regardless of transfer outcome. */
    GPIOD->BSRR = GPIO_BSRR_BR_2;

    if (failed) {
        ++failed_count;
    }

    finished_ms = bsp_time_ms();
    latch_pending = true;
    busy = false;
}

static bool prv_dma_phase_valid(bool first_half) {
    uint32_t remaining = DMA1_Channel1->CNDTR;

    if (first_half) {
        /* After HT, DMA must still be reading half 1. */
        return remaining > 0U && remaining <= WS2812_HALF_WORDS;
    }

    /* After TC, DMA must still be reading half 0. */
    return remaining > WS2812_HALF_WORDS;
}

static void prv_half_completed(uint32_t* completed_half, bool first_half) {
    if (!prv_dma_phase_valid(first_half)) {
        prv_stop_transfer(true);
        return;
    }

    ++completed_halves;

    if (completed_halves >= required_halves) {
        prv_stop_transfer(false);
        return;
    }

    /* Refill the half not currently being consumed. */
    prv_fill_half(completed_half);

    /* Check that DMA did not catch up during refill. */
    if (!prv_dma_phase_valid(first_half)) {
        prv_stop_transfer(true);
    }
}

void bsp_ws2812_dma_irq(void) {
    uint32_t flags = DMA1->ISR;
    if (!busy) {
        DMA1->IFCR = DMA_IFCR_CTCIF1 | DMA_IFCR_CHTIF1 | DMA_IFCR_CTEIF1;
        return;
    }
    if ((flags & DMA_ISR_TEIF1) != 0U) {
        prv_stop_transfer(true);
    } else if ((flags & (DMA_ISR_HTIF1 | DMA_ISR_TCIF1)) == (DMA_ISR_HTIF1 | DMA_ISR_TCIF1)) {
        prv_stop_transfer(true);
    } else if ((flags & DMA_ISR_HTIF1) != 0U) {
        DMA1->IFCR = DMA_IFCR_CHTIF1;
        prv_half_completed(&dma_buffer[0], true);
    } else if ((flags & DMA_ISR_TCIF1) != 0U) {
        DMA1->IFCR = DMA_IFCR_CTCIF1;
        prv_half_completed(&dma_buffer[WS2812_HALF_WORDS], false);
    }
}

bool bsp_ws2812_init(void) {
    if (initialized) {
        return true;
    }

    const uint32_t dma_mask =
        DMA_CCR_EN | DMA_CCR_DIR | DMA_CCR_PINC | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_PSIZE | DMA_CCR_MSIZE;
    const uint32_t dma_expected = DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_PSIZE_1 | DMA_CCR_MSIZE_1;
    if (SystemCoreClock != PLATFORM_HCLK_HZ ||
        (RCC->CFGR & RCC_CFGR_PPRE) != 0U ||
        (RCC->APB1ENR & RCC_APB1ENR_TIM2EN) == 0U ||
        TIM2->PSC != 0U ||
        TIM2->ARR != BSP_TIM2_ARR ||
        TIM2->CCR3 != BSP_TIM2_CCR3 ||
        (DMA1_Channel1->CCR & dma_mask) != dma_expected) {
        return false;
    }

    /* CC3 compare match generates DMA requests. */
    TIM2->CR2 &= ~TIM_CR2_CCDS;

    GPIOD->BSRR = GPIO_BSRR_BR_2;

    busy = false;
    latch_pending = false;
    initialized = true;

    return true;
}

bool bsp_ws2812_is_busy(void) {
    uint32_t now = bsp_time_ms();

    if (busy && (uint32_t)(now - started_ms) >= WS2812_TIMEOUT_MS) {

        /*
         * Called from foreground only.
         * Exclude the DMA ISR while aborting a stuck transfer.
         */
        uint32_t irq_enabled = NVIC_GetEnableIRQ(DMA1_Channel1_IRQn);

        NVIC_DisableIRQ(DMA1_Channel1_IRQn);

        if (busy && (uint32_t)(bsp_time_ms() - started_ms) >= WS2812_TIMEOUT_MS) {
            prv_stop_transfer(true);
        }

        if (irq_enabled != 0U) {
            NVIC_EnableIRQ(DMA1_Channel1_IRQn);
        }
    }

    if (busy) {
        return true;
    }

    if (latch_pending) {
        if ((uint32_t)(bsp_time_ms() - finished_ms) < WS2812_LATCH_MS) {
            return true;
        }

        latch_pending = false;
    }

    return false;
}

bool bsp_ws2812_show(const bsp_ws2812_rgb_t* colors, size_t count) {
    if (!initialized || colors == NULL || count == 0U || count > BSP_WS2812_MAX_LEDS || bsp_ws2812_is_busy()) {
        return false;
    }

    if ((DMA1_Channel1->CCR & DMA_CCR_EN) != 0U || (TIM2->CR1 & TIM_CR1_CEN) != 0U) {
        prv_stop_transfer(true);
        return false;
    }

    memcpy(frame, colors, count * sizeof(frame[0]));

    frame_count = (uint8_t)count;
    next_led = 0U;
    completed_halves = 0U;
    required_halves = (uint8_t)((count + WS2812_LEDS_PER_HALF - 1U) / WS2812_LEDS_PER_HALF);

    /* Prime both DMA halves before starting the timer. */
    prv_fill_half(&dma_buffer[0]);
    prv_fill_half(&dma_buffer[WS2812_HALF_WORDS]);

    busy = true;
    started_ms = bsp_time_ms();

    GPIOD->BSRR = GPIO_BSRR_BR_2;

    TIM2->CNT = 0U;
    TIM2->SR = ~TIM_SR_CC3IF;
    DMA1_Channel1->CCR &= ~DMA_CCR_EN;
    (void)DMA1_Channel1->CCR;
    __DSB();
    DMA1->IFCR = DMA_IFCR_CTCIF1 | DMA_IFCR_CHTIF1 | DMA_IFCR_CTEIF1;
    DMA1_Channel1->CPAR = (uint32_t)&GPIOD->BSRR;
    DMA1_Channel1->CMAR = (uint32_t)dma_buffer;
    DMA1_Channel1->CNDTR = WS2812_BUFFER_WORDS;
    DMA1_Channel1->CCR = DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_PL | DMA_CCR_PSIZE_1 | DMA_CCR_MSIZE_1 |
                         DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_TEIE;
    __DMB();
    DMA1_Channel1->CCR |= DMA_CCR_EN;
    TIM2->DIER |= TIM_DIER_CC3DE;
    TIM2->CCER |= TIM_CCER_CC3E;
    TIM2->CR1 |= TIM_CR1_CEN;

    return true;
}

uint32_t bsp_ws2812_error_count(void) {
    return failed_count;
}

void bsp_ws2812_hw_init(void) {
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;
    TIM2->CR1 = 0U;
    TIM2->CR2 = 0U;
    TIM2->SMCR = 0U;
    TIM2->DIER = 0U;
    TIM2->PSC = 0U;
    TIM2->ARR = (uint32_t)BSP_TIM2_ARR;
    TIM2->CCR3 = (uint32_t)BSP_TIM2_CCR3;
    TIM2->CCMR2 = 0U;
    TIM2->CCER = 0U;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0U;
    DMA1_Channel1->CCR = DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_PSIZE_1 | DMA_CCR_MSIZE_1 | DMA_CCR_PL;
}
