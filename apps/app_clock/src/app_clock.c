#include "app_clock.h"
#include "bsp_rtc.h"
#include "bsp_time.h"

#include <stddef.h>

/* Allow one full 32-second calibration window plus a final attempt. */
#define TRIM_RETRY_MS 1000U
#define TRIM_RETRIES  33U

static int16_t trim_target_ppm;
static uint8_t trim_retries;
static uint32_t last_trim_ms;

/**
 * \brief           Check whether a Gregorian calendar year has a leap day
 * \param[in]       year: Calendar year.
 * \return          `true` if February has 29 days, otherwise `false`.
 */
static bool prv_is_leap_year(uint16_t year) {
    return (year % 4U == 0U) && (year % 100U != 0U || year % 400U == 0U);
}

/**
 * \brief           Get the number of days in a supported calendar month
 * \param[in]       year: Full calendar year
 * \param[in]       month: Calendar month in the range `1..12`
 * \return          Number of days, or `0` outside the supported calendar
 */
uint8_t app_clock_days_in_month(uint16_t year, uint8_t month) {
    static const uint8_t days[] = {
        31U,
        28U,
        31U,
        30U,
        31U,
        30U,
        31U,
        31U,
        30U,
        31U,
        30U,
        31U,
    };

    if (year < APP_CLOCK_YEAR_MIN || year > APP_CLOCK_YEAR_MAX || month < 1U || month > 12U) {
        return 0U;
    }
    if (month == 2U && prv_is_leap_year(year)) {
        return 29U;
    }

    return days[month - 1U];
}

bool app_clock_datetime_is_valid(const app_clock_datetime_t* datetime) {
    uint8_t days;

    if (datetime == NULL) {
        return false;
    }

    days = app_clock_days_in_month(datetime->year, datetime->month);

    if ((datetime->day < 1U) || (datetime->day > days)) {
        return false;
    }

    if (datetime->hour > 23U) {
        return false;
    }

    if (datetime->minute > 59U) {
        return false;
    }

    if (datetime->second > 59U) {
        return false;
    }

    return true;
}

static app_clock_weekday_t prv_weekday_calc(uint16_t year, uint8_t month, uint8_t day) {
    static const uint8_t offsets[] = {
        0U,
        3U,
        2U,
        5U,
        0U,
        3U,
        5U,
        1U,
        4U,
        6U,
        2U,
        4U,
    };

    uint16_t adjusted_year;
    uint8_t weekday;

    adjusted_year = year;

    if (month < 3U) {
        --adjusted_year;
    }

    weekday = (uint8_t)((adjusted_year + (adjusted_year / 4U) - (adjusted_year / 100U) + (adjusted_year / 400U) +
                         offsets[month - 1U] + day) %
                        7U);

    if (weekday == 0U) {
        return APP_CLOCK_WEEKDAY_SUNDAY;
    }

    return (app_clock_weekday_t)weekday;
}

bool app_clock_get(app_clock_datetime_t* datetime) {
    bsp_rtc_datetime_t bsp_rtc_datetime;

    if (datetime == NULL) {
        return false;
    }

    if (!bsp_rtc_read(&bsp_rtc_datetime)) {
        return false;
    }

    datetime->year = bsp_rtc_datetime.year;
    datetime->month = bsp_rtc_datetime.month;
    datetime->day = bsp_rtc_datetime.day;
    datetime->weekday = (app_clock_weekday_t)bsp_rtc_datetime.weekday;

    datetime->hour = bsp_rtc_datetime.hour;
    datetime->minute = bsp_rtc_datetime.minute;
    datetime->second = bsp_rtc_datetime.second;
    datetime->fraction_256 = bsp_rtc_datetime.fraction_256;

    return true;
}

/**
 * \brief           Validate and write the calendar in one RTC update
 * \param[in]       datetime: Requested calendar fields. The weekday is calculated.
 * \return          Write result or the reason the calendar was rejected.
 */
app_clock_set_result_t app_clock_set(const app_clock_datetime_t* datetime) {
    bsp_rtc_datetime_t bsp_rtc_datetime = {0};

    if (!app_clock_datetime_is_valid(datetime)) {
        return APP_CLOCK_SET_INVALID_DATETIME;
    }

    bsp_rtc_datetime.hour = datetime->hour;
    bsp_rtc_datetime.minute = datetime->minute;
    bsp_rtc_datetime.second = datetime->second;

    bsp_rtc_datetime.year = datetime->year;

    bsp_rtc_datetime.month = datetime->month;
    bsp_rtc_datetime.day = datetime->day;

    bsp_rtc_datetime.weekday = (uint8_t)prv_weekday_calc(datetime->year, datetime->month, datetime->day);

    return bsp_rtc_write(&bsp_rtc_datetime) ? APP_CLOCK_SET_OK : APP_CLOCK_SET_RTC_ERROR;
}

/**
 * \brief           Synchronize to the nearest minute, including midnight and year rollover
 * \return          True after a successful calendar write
 */
bool app_clock_round_minute(void) {
    app_clock_datetime_t time;

    if (!app_clock_get(&time) || !app_clock_datetime_is_valid(&time)) {
        return false;
    }
    if (time.second >= 30U) {
        ++time.minute;
    }
    if (time.minute == 60U) {
        time.minute = 0U;
        ++time.hour;
    }
    if (time.hour == 24U) {
        time.hour = 0U;
        ++time.day;
        if (time.day > app_clock_days_in_month(time.year, time.month)) {
            time.day = 1U;
            ++time.month;
            if (time.month == 13U) {
                time.month = 1U;
                time.year = time.year == APP_CLOCK_YEAR_MAX ? APP_CLOCK_YEAR_MIN : time.year + 1U;
            }
        }
    }
    time.second = 0U;
    return app_clock_set(&time) == APP_CLOCK_SET_OK;
}

/**
 * \brief           Restore the requested correction without blocking clock startup
 * \param[in]       ppm: Saved or factory correction in parts per million
 */
void app_clock_restore_calibration(int16_t ppm) {
    trim_target_ppm = ppm;
    trim_retries = bsp_rtc_calibrate(ppm, 0U) ? 0U : TRIM_RETRIES;
    last_trim_ms = bsp_time_ms();
}

/**
 * \brief           Retry a deferred startup correction from the foreground
 */
void app_clock_process(void) {
    if (trim_retries == 0U || (uint32_t)(bsp_time_ms() - last_trim_ms) < TRIM_RETRY_MS) {
        return;
    }
    last_trim_ms = bsp_time_ms();
    --trim_retries;
    if (bsp_rtc_calibrate(trim_target_ppm, 0U)) {
        trim_retries = 0U;
    }
}

/**
 * \brief           Set the RTC rate and supersede any pending startup correction on success
 * \param[in]       ppm: Signed correction in parts per million
 * \return          True if supported and accepted by the RTC
 */
bool app_clock_calibrate(int32_t ppm) {
    if (ppm < INT16_MIN || ppm > INT16_MAX || !bsp_rtc_calibrate((int16_t)ppm, 20U)) {
        return false;
    }
    trim_target_ppm = (int16_t)ppm;
    trim_retries = 0U;
    return true;
}

/**
 * \brief           Read the RTC rate correction
 * \return          Signed correction in ppm
 */
int16_t app_clock_calibration(void) {
    return bsp_rtc_calibration();
}

/**
 * \brief           Get calendar availability and the correction to persist
 * \return          Current RTC status and requested correction
 */
app_clock_status_t app_clock_get_status(void) {
    bsp_rtc_status_t hardware = bsp_rtc_get_status();

    return (app_clock_status_t){
        .rtc_ready = hardware.ready,
        .source_ready = hardware.source_ready,
        .trim_target_ppm = trim_target_ppm,
    };
}
