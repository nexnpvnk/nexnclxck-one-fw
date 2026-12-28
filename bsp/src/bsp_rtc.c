#include "bsp_rtc.h"
#include <stddef.h>
#include "bsp_hw.h"
#include "bsp_time.h"

/* The synchronous counter counts down from 255 to zero once per second. */
#define BSP_RTC_PREDIV_S 255U

static bool ready;

static bool prv_wait_flag(uint32_t flag) {
    uint32_t start = bsp_time_ms();
    while ((RTC->ISR & flag) == 0U) {
        if ((uint32_t)(bsp_time_ms() - start) >= 1000U) {
            return false;
        }
    }
    return true;
}

/* WPR must be unlocked. Writing ones preserves unrelated write-zero flags. */
static bool prv_sync_shadow(void) {
    if ((RTC->CR & RTC_CR_BYPSHAD) != 0U) {
        RTC->CR &= ~RTC_CR_BYPSHAD;
    }
    RTC->ISR = ~(RTC_ISR_RSF | RTC_ISR_INIT);
    return prv_wait_flag(RTC_ISR_RSF);
}

/**
 * \brief           Check the clock source and unlock the RTC registers
 * \return          True when the caller must lock the registers after use
 */
static bool prv_rtc_unlock(void) {
    if ((RCC->BDCR & (RCC_BDCR_RTCEN | RCC_BDCR_LSERDY)) != (RCC_BDCR_RTCEN | RCC_BDCR_LSERDY)) {
        ready = false;
        return false;
    }
    PWR->CR |= PWR_CR_DBP;
    RTC->WPR = 0xCAU;
    RTC->WPR = 0x53U;
    return true;
}

/**
 * \brief           Enter calendar initialization with write protection disabled
 * \return          True when the RTC is ready to accept new calendar fields
 */
static bool prv_rtc_begin_update(void) {
    if (!prv_rtc_unlock()) {
        return false;
    }
    /* ES0202 2.11.4: synchronize shadow registers before re-entering INIT. */
    if ((RTC->ISR & RTC_ISR_INITS) != 0U && !prv_sync_shadow()) {
        RTC->WPR = 0xFFU;
        ready = false;
        return false;
    }
    RTC->ISR |= RTC_ISR_INIT;
    if (!prv_wait_flag(RTC_ISR_INITF)) {
        RTC->ISR &= ~RTC_ISR_INIT;
        RTC->WPR = 0xFFU;
        ready = false;
        return false;
    }
    return true;
}

static bool prv_rtc_end_update(void) {
    RTC->ISR &= ~RTC_ISR_INIT;
    ready = prv_sync_shadow();
    RTC->WPR = 0xFFU;
    return ready;
}

/**
 * \brief           Synchronize a retained clock or configure the calendar on first use
 */
void bsp_rtc_hw_init(void) {
    const uint32_t output = RTC_CR_COE | RTC_CR_COSEL;
    const uint32_t control_mask = RTC_CR_FMT | RTC_CR_OSEL | RTC_CR_POL | RTC_CR_BYPSHAD | output;
    const uint32_t prescaler = RTC_PRER_PREDIV_A | BSP_RTC_PREDIV_S;

    /* Keep the digital input enabled for PC13 readback. RTC_CALIB overrides
     * the output driver independently of the GPIO mode. No pull on the LED. */
    GPIOC->MODER &= ~GPIO_MODER_MODER13;
    GPIOC->PUPDR &= ~GPIO_PUPDR_PUPDR13;
    /* A retained calendar can have year 00. Check the actual configuration
     * instead of using INITS alone, and preserve the running subsecond phase. */
    if ((RTC->ISR & RTC_ISR_INIT) == 0U &&
        (RTC->CR & control_mask) == output &&
        RTC->PRER == prescaler &&
        (RTC->TAFCR & RTC_TAFCR_ALARMOUTTYPE) == 0U) {
        if (prv_rtc_unlock()) {
            ready = prv_sync_shadow();
            RTC->WPR = 0xFFU;
        }
        if (!ready) {
            Error_Handler();
        }
        return;
    }
    if (!prv_rtc_begin_update()) {
        Error_Handler();
    }
    RTC->CR = (RTC->CR & ~control_mask) | output;
    RTC->PRER = BSP_RTC_PREDIV_S;
    RTC->PRER = prescaler;
    RTC->TAFCR &= ~RTC_TAFCR_ALARMOUTTYPE;
    if (!prv_rtc_end_update()) {
        Error_Handler();
    }
}

#define BSP_RTC_YEAR_BASE 2000U

static uint8_t prv_from_bcd(uint32_t value) {
    return (uint8_t)((value >> 4U) * 10U + (value & 15U));
}

static uint32_t prv_to_bcd(uint32_t value) {
    return ((value / 10U) << 4U) | (value % 10U);
}

bool bsp_rtc_read(bsp_rtc_datetime_t* datetime) {
    if (datetime == NULL || !ready) {
        return false;
    }
    /* ES0202 2.11.2: retry if SSR changed during the shadow snapshot.
     * Every SSR/TR read is followed by DR to release the shadow lock. */
    for (unsigned attempt = 0U; attempt < 3U; ++attempt) {
        uint32_t subsecond = RTC->SSR;
        uint32_t time = RTC->TR;
        uint32_t date = RTC->DR;
        uint32_t after = RTC->SSR;
        (void)RTC->DR;
        if (subsecond != after) {
            continue;
        }
        datetime->year = BSP_RTC_YEAR_BASE + prv_from_bcd((date & (RTC_DR_YT | RTC_DR_YU)) >> RTC_DR_YU_Pos);
        datetime->month = prv_from_bcd((date & (RTC_DR_MT | RTC_DR_MU)) >> RTC_DR_MU_Pos);
        datetime->day = prv_from_bcd((date & (RTC_DR_DT | RTC_DR_DU)) >> RTC_DR_DU_Pos);
        datetime->weekday = (uint8_t)((date & RTC_DR_WDU) >> RTC_DR_WDU_Pos);
        datetime->hour = prv_from_bcd((time & (RTC_TR_HT | RTC_TR_HU)) >> RTC_TR_HU_Pos);
        datetime->minute = prv_from_bcd((time & (RTC_TR_MNT | RTC_TR_MNU)) >> RTC_TR_MNU_Pos);
        datetime->second = prv_from_bcd((time & (RTC_TR_ST | RTC_TR_SU)) >> RTC_TR_SU_Pos);
        datetime->fraction_256 = (uint8_t)(BSP_RTC_PREDIV_S - subsecond);
        return true;
    }
    return false;
}

bool bsp_rtc_write(const bsp_rtc_datetime_t* datetime) {
    if (datetime == NULL ||
        datetime->year < 2000U ||
        datetime->year > 2099U ||
        datetime->month < 1U ||
        datetime->month > 12U ||
        datetime->day < 1U ||
        datetime->day > 31U ||
        datetime->weekday < 1U ||
        datetime->weekday > 7U ||
        datetime->hour > 23U ||
        datetime->minute > 59U ||
        datetime->second > 59U) {
        return false;
    }
    if (!prv_rtc_begin_update()) {
        return false;
    }
    /* Date and time are written in the same INIT session. */
    RTC->TR = (prv_to_bcd(datetime->hour) << RTC_TR_HU_Pos) | (prv_to_bcd(datetime->minute) << RTC_TR_MNU_Pos) |
              (prv_to_bcd(datetime->second) << RTC_TR_SU_Pos);
    RTC->DR = (prv_to_bcd(datetime->year - BSP_RTC_YEAR_BASE) << RTC_DR_YU_Pos) |
              ((uint32_t)datetime->weekday << RTC_DR_WDU_Pos) | (prv_to_bcd(datetime->month) << RTC_DR_MU_Pos) |
              (prv_to_bcd(datetime->day) << RTC_DR_DU_Pos);
    RTC->CR |= RTC_CR_COE | RTC_CR_COSEL;
    return prv_rtc_end_update();
}

/**
 * \brief           Apply smooth calibration over 32 seconds without stopping the calendar
 * \param[in]       ppm: Signed correction, positive speeds up the clock
 * \param[in]       timeout_ms: Maximum wait for a pending write, zero for an immediate attempt
 * \return          True when the requested calibration is programmed
 */
bool bsp_rtc_calibrate(int16_t ppm, uint32_t timeout_ms) {
    uint32_t magnitude = (uint32_t)(ppm < 0 ? -ppm : ppm);
    /* 2^20 oscillator cycles per window. 1048576 / 1000000 = 16384 / 15625. */
    uint32_t pulses = (magnitude * 16384U + 7812U) / 15625U;
    uint32_t value = ppm > 0 ? RTC_CALR_CALP | (512U - pulses) : pulses;
    uint32_t start = bsp_time_ms();

    if (!ready || ppm < -487 || ppm > 488) {
        return false;
    }
    if (RTC->CALR == value) {
        return true;
    }
    /* A previous write may still be pending after reset. */
    while ((RTC->ISR & RTC_ISR_RECALPF) != 0U) {
        if ((uint32_t)(bsp_time_ms() - start) >= timeout_ms) {
            return false;
        }
    }
    RTC->WPR = 0xCAU;
    RTC->WPR = 0x53U;
    RTC->CALR = value;
    RTC->WPR = 0xFFU;
    return RTC->CALR == value;
}

/**
 * \brief           Read the programmed 32-second correction
 * \return          Signed correction rounded to whole ppm
 */
int16_t bsp_rtc_calibration(void) {
    uint32_t value = RTC->CALR;
    int32_t pulses = ((value & RTC_CALR_CALP) != 0U ? 512 : 0) - (int32_t)(value & RTC_CALR_CALM);

    return (int16_t)((pulses * 15625 + (pulses < 0 ? -8192 : 8192)) / 16384);
}

bsp_rtc_status_t bsp_rtc_get_status(void) {
    return (bsp_rtc_status_t){
        .ready = ready,
        .source_ready = (RCC->BDCR & RCC_BDCR_LSERDY) != 0U,
    };
}
