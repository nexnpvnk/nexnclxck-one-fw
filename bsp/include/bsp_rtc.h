#ifndef BSP_RTC_H
#define BSP_RTC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t weekday;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t fraction_256; /* Elapsed 1/256 s ticks in the snapshot. Ignored on write. */
} bsp_rtc_datetime_t;

typedef struct {
    bool ready;
    bool source_ready;
} bsp_rtc_status_t;

bool bsp_rtc_read(bsp_rtc_datetime_t* datetime);
bool bsp_rtc_write(const bsp_rtc_datetime_t* datetime);
bool bsp_rtc_calibrate(int16_t ppm, uint32_t timeout_ms);
int16_t bsp_rtc_calibration(void);
bsp_rtc_status_t bsp_rtc_get_status(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_RTC_H */
