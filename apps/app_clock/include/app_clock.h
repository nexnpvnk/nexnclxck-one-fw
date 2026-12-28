#ifndef APP_CLOCK_H
#define APP_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#define APP_CLOCK_YEAR_MIN 2000U
#define APP_CLOCK_YEAR_MAX 2099U

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    APP_CLOCK_WEEKDAY_MONDAY = 1,
    APP_CLOCK_WEEKDAY_TUESDAY,
    APP_CLOCK_WEEKDAY_WEDNESDAY,
    APP_CLOCK_WEEKDAY_THURSDAY,
    APP_CLOCK_WEEKDAY_FRIDAY,
    APP_CLOCK_WEEKDAY_SATURDAY,
    APP_CLOCK_WEEKDAY_SUNDAY,
} app_clock_weekday_t;

typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    app_clock_weekday_t weekday;

    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t fraction_256; /* Elapsed 1/256 s ticks in the snapshot. Ignored on write. */
} app_clock_datetime_t;

typedef struct {
    bool rtc_ready;
    bool source_ready;
    int16_t trim_target_ppm; /*!< User preference, retained even if the RTC cannot accept it yet. */
} app_clock_status_t;

typedef enum {
    APP_CLOCK_SET_OK,
    APP_CLOCK_SET_INVALID_DATETIME,
    APP_CLOCK_SET_RTC_ERROR,
} app_clock_set_result_t;

/* Read a consistent calendar snapshot from the running RTC. */
bool app_clock_get(app_clock_datetime_t* datetime);
app_clock_set_result_t app_clock_set(const app_clock_datetime_t* datetime);
bool app_clock_round_minute(void);
void app_clock_restore_calibration(int16_t ppm);
void app_clock_process(void);
bool app_clock_calibrate(int32_t ppm);
int16_t app_clock_calibration(void);
uint8_t app_clock_days_in_month(uint16_t year, uint8_t month);
/* Pure calendar validation (2000..2099); does not access the RTC. */
bool app_clock_datetime_is_valid(const app_clock_datetime_t* datetime);

app_clock_status_t app_clock_get_status(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_CLOCK_H */
