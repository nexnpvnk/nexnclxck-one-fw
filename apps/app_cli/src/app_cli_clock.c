#include "app_cli_clock.h"

#include <stdbool.h>
#include <stdint.h>

#include "app_cli_args.h"
#include "app_clock.h"
#include "app_settings.h"
#include "wsh_shell.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_DATE, OPT_TIME, OPT_PPM, OPT_ERROR, OPT_DAYS, OPT_END };

static const WshShellOption_t options[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show status")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_DATE, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-d", "--date", "Date YYYY-MM-DD (2000..2099)")},
    {OPT_TIME, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-t", "--time", "Time HH:MM:SS (24 h)")},
    {OPT_PPM, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-p", "--ppm", "RTC trim (-487..488 ppm, 0 resets)")},
    {OPT_ERROR, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-e", "--error", "Seconds gained (+) or lost (-)")},
    {OPT_DAYS, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-n", "--days", "Elapsed days (1..9999)")},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const char* const clock_weekday_names[] = {
    "n/a",
    "Mon",
    "Tue",
    "Wed",
    "Thu",
    "Fri",
    "Sat",
    "Sun",
};

static bool prv_is_digit(char character) {
    return (character >= '0') && (character <= '9');
}

static uint8_t prv_parse_u8_2(const char* str) {
    return (uint8_t)(((uint8_t)(str[0] - '0') * 10U) + (uint8_t)(str[1] - '0'));
}

/**
 * \brief           Convert four prevalidated decimal digits to an unsigned value
 * \param[in]       str: Pointer to the first digit.
 * \return          Value represented by the four digits.
 */
static uint16_t prv_parse_u16_4(const char* str) {
    return (uint16_t)(((uint16_t)(str[0] - '0') * 1000U) + ((uint16_t)(str[1] - '0') * 100U) +
                      ((uint16_t)(str[2] - '0') * 10U) + (uint16_t)(str[3] - '0'));
}

static bool prv_parse_date(const char* str, app_clock_datetime_t* datetime) {
    if ((str == NULL) || (datetime == NULL)) {
        return false;
    }

    if (WSH_SHELL_STRLEN(str) != 10U) {
        return false;
    }

    if ((str[4] != '-') || (str[7] != '-')) {
        return false;
    }

    if (!prv_is_digit(str[0]) ||
        !prv_is_digit(str[1]) ||
        !prv_is_digit(str[2]) ||
        !prv_is_digit(str[3]) ||
        !prv_is_digit(str[5]) ||
        !prv_is_digit(str[6]) ||
        !prv_is_digit(str[8]) ||
        !prv_is_digit(str[9])) {
        return false;
    }

    datetime->year = prv_parse_u16_4(&str[0]);
    datetime->month = prv_parse_u8_2(&str[5]);
    datetime->day = prv_parse_u8_2(&str[8]);

    return true;
}

static bool prv_parse_time(const char* str, app_clock_datetime_t* datetime) {
    if ((str == NULL) || (datetime == NULL)) {
        return false;
    }

    if (WSH_SHELL_STRLEN(str) != 8U) {
        return false;
    }

    if ((str[2] != ':') || (str[5] != ':')) {
        return false;
    }

    if (!prv_is_digit(str[0]) ||
        !prv_is_digit(str[1]) ||
        !prv_is_digit(str[3]) ||
        !prv_is_digit(str[4]) ||
        !prv_is_digit(str[6]) ||
        !prv_is_digit(str[7])) {
        return false;
    }

    datetime->hour = prv_parse_u8_2(&str[0]);
    datetime->minute = prv_parse_u8_2(&str[3]);
    datetime->second = prv_parse_u8_2(&str[6]);

    return true;
}

/**
 * \brief           Show the RTC source, calendar and programmed trim after a read or update
 * \param[in]       updated: Whether a calendar or trim change already succeeded
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_print_status(bool updated) {
    app_clock_status_t status = app_clock_get_status();
    app_clock_datetime_t datetime;
    int16_t trim = app_clock_calibration();
    const char* weekday = clock_weekday_names[0];
    bool available = app_clock_get(&datetime);

    WSH_SHELL_PRINT_SYS(
        "RTC          : %s\n"
        "Source       : %s\n",
        status.rtc_ready ? "ready" : "not ready",
        status.source_ready ? "LSE" : "LSE (not ready)"
    );
    if (available) {
        if (datetime.weekday >= APP_CLOCK_WEEKDAY_MONDAY && datetime.weekday <= APP_CLOCK_WEEKDAY_SUNDAY) {
            weekday = clock_weekday_names[datetime.weekday];
        }
        WSH_SHELL_PRINT_SYS(
            "Date         : %04u-%02u-%02u\n"
            "Time         : %02u:%02u:%02u\n"
            "Weekday      : %s\n",
            (unsigned)datetime.year,
            (unsigned)datetime.month,
            (unsigned)datetime.day,
            (unsigned)datetime.hour,
            (unsigned)datetime.minute,
            (unsigned)datetime.second,
            weekday
        );
    }
    WSH_SHELL_PRINT_SYS("Trim         : %d ppm\n", (int)trim);
    if (trim != status.trim_target_ppm) {
        WSH_SHELL_PRINT_WARN("Trim target %d ppm not applied\n", (int)status.trim_target_ppm);
    }
    if (!available) {
        WSH_SHELL_PRINT_ERR("%sRTC read failed\n", updated ? "Change applied. " : "");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Apply an absolute rate or compensate measured drift at the current rate
 * \param[in]       values: Parsed clock options
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_calibrate(const char* values[]) {
    bool absolute = values[OPT_PPM] != NULL;
    const char* text = absolute ? values[OPT_PPM] : values[OPT_ERROR];
    uint32_t days = 0U;
    uint32_t magnitude = 0U;
    int32_t ppm;

    if (text == NULL ||
        (absolute && (values[OPT_ERROR] != NULL || values[OPT_DAYS] != NULL)) ||
        (!absolute && values[OPT_DAYS] == NULL)) {
        WSH_SHELL_PRINT_WARN("Use --ppm alone or --error with --days\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_cli_parse_decimal(text + (*text == '-' || *text == '+'), 999999U, &magnitude)) {
        WSH_SHELL_PRINT_WARN(
            "%s expects %s\n",
            absolute ? "--ppm" : "--error",
            absolute ? "-487..488" : "-999999..999999"
        );
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!absolute) {
        if (!app_cli_read_optional_decimal(values[OPT_DAYS], "--days", 1U, 9999U, &days)) {
            return WSH_SHELL_RET_STATE_ERR_PARAM;
        }
        /* 1e6 / 86400 = 625 / 54. Round the magnitude before assigning the sign. */
        magnitude = (magnitude * 625U + days * 27U) / (days * 54U);
    }
    ppm = *text == '-' ? -(int32_t)magnitude : (int32_t)magnitude;
    if (!absolute) {
        ppm = app_clock_calibration() - ppm;
    }
    if (ppm < -487 || ppm > 488) {
        WSH_SHELL_PRINT_WARN("%s\n", absolute ? "--ppm expects -487..488" : "Calculated trim outside -487..488 ppm");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_clock_calibrate(ppm)) {
        WSH_SHELL_PRINT_ERR("RTC calibration failed\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    app_settings_request_save();
    return prv_print_status(true);
}

/**
 * \brief           Read the clock or apply one complete calendar or calibration request
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_clock_datetime_t datetime = {0};
    app_cli_args_result_t args_result;
    app_clock_set_result_t set_result;
    const char* values[OPT_END];
    const char* date_text;
    const char* time_text;

    args_result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (argc == 1U) {
        return prv_print_status(false);
    }
    date_text = values[OPT_DATE];
    time_text = values[OPT_TIME];
    if (values[OPT_PPM] != NULL || values[OPT_ERROR] != NULL || values[OPT_DAYS] != NULL) {
        if (date_text != NULL || time_text != NULL) {
            WSH_SHELL_PRINT_WARN("Use calendar and trim options separately\n");
            return WSH_SHELL_RET_STATE_ERR_PARAM;
        }
        return prv_calibrate(values);
    }
    if (date_text == NULL || time_text == NULL) {
        WSH_SHELL_PRINT_WARN("--date and --time must be specified together\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (!prv_parse_date(date_text, &datetime)) {
        WSH_SHELL_PRINT_WARN("--date expects YYYY-MM-DD\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (!prv_parse_time(time_text, &datetime)) {
        WSH_SHELL_PRINT_WARN("--time expects HH:MM:SS\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    set_result = app_clock_set(&datetime);
    if (set_result == APP_CLOCK_SET_INVALID_DATETIME) {
        WSH_SHELL_PRINT_WARN("Invalid calendar date or time\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (set_result != APP_CLOCK_SET_OK) {
        WSH_SHELL_PRINT_ERR("RTC write failed\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }

    return prv_print_status(true);
}

const WshShellCmd_t app_cli_clock_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "clock",
    .Descr = "Show clock or update date + time, ppm, or error + days",
    .Options = options,
    .OptNum = WSH_SHELL_ARR_LEN(options),
    .Handler = prv_handler,
};
