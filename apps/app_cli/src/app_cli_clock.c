#include "app_cli_clock.h"

#include <stdbool.h>
#include <stdint.h>

#include "app_cli_args.h"
#include "app_clock.h"
#include "app_ui.h"
#include "wsh_shell.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_DATE, OPT_TIME, OPT_PPM, OPT_ERROR, OPT_DAYS, OPT_END };

static const WshShellOption_t clock_set_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Date + time, ppm, or error + days")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_DATE, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-d", "--date", "Date YYYY-MM-DD (2000..2099)")},
    {OPT_TIME, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-t", "--time", "Time HH:MM:SS (00:00:00..23:59:59)")},
    {OPT_PPM, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-p", "--ppm", "-487..488, 0 resets")},
    {OPT_ERROR, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-e", "--error", "Seconds gained (+) or lost (-)")},
    {OPT_DAYS, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-n", "--days", "Elapsed days (1..9999)")},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const char* const clock_weekday_names[] = {
    "???",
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

static void prv_print_datetime(const app_clock_datetime_t* datetime) {

    const char* weekday = "???";

    if ((datetime->weekday >= APP_CLOCK_WEEKDAY_MONDAY) && (datetime->weekday <= APP_CLOCK_WEEKDAY_SUNDAY)) {
        weekday = clock_weekday_names[datetime->weekday];
    }

    WSH_SHELL_PRINT_SYS(
        "%s %04u-%02u-%02u %02u:%02u:%02u\n",
        weekday,
        (unsigned)datetime->year,
        (unsigned)datetime->month,
        (unsigned)datetime->day,
        (unsigned)datetime->hour,
        (unsigned)datetime->minute,
        (unsigned)datetime->second
    );
}

/**
 * \brief           Show RTC status and date/time after validating command syntax
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_read_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_clock_status_t status;
    app_clock_datetime_t datetime;
    app_cli_args_result_t args_result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);
    int16_t trim;

    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    status = app_clock_get_status();
    trim = app_clock_calibration();
    WSH_SHELL_PRINT_SYS(
        "RTC      : %s\n"
        "SOURCE   : %s\n"
        "Trim     : %d ppm\n",
        status.rtc_ready ? "ready" : "not ready",
        status.source_ready ? "ready" : "not ready",
        (int)trim
    );
    if (trim != status.trim_target_ppm) {
        WSH_SHELL_PRINT_WARN("Trim target %d ppm not applied\n", (int)status.trim_target_ppm);
    }

    if (!app_clock_get(&datetime)) {
        WSH_SHELL_PRINT_ERR("RTC read failed\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }

    WSH_SHELL_PRINT_SYS("Date/Time: ");
    prv_print_datetime(&datetime);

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
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_cli_read_optional_decimal(text + (*text == '-' || *text == '+'), "magnitude", 0U, 999999U, &magnitude) ||
        !app_cli_read_optional_decimal(values[OPT_DAYS], "--days", 1U, 9999U, &days)) {
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!absolute) {
        /* 1e6 / 86400 = 625 / 54. Round the magnitude before assigning the sign. */
        magnitude = (magnitude * 625U + days * 27U) / (days * 54U);
    }
    ppm = *text == '-' ? -(int32_t)magnitude : (int32_t)magnitude;
    if (!absolute) {
        ppm = app_clock_calibration() - ppm;
    }
    if (!app_clock_calibrate(ppm)) {
        WSH_SHELL_PRINT_ERR("RTC busy or trim outside -487..488 ppm\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    app_ui_request_save();
    WSH_SHELL_PRINT_INFO("Trim %d ppm\n", (int)ppm);
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Validate the complete date/time before updating the RTC
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_set_handler(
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
    date_text = values[OPT_DATE];
    time_text = values[OPT_TIME];
    if (values[OPT_PPM] != NULL || values[OPT_ERROR] != NULL || values[OPT_DAYS] != NULL) {
        return date_text == NULL && time_text == NULL ? prv_calibrate(values) : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (date_text == NULL || time_text == NULL) {
        WSH_SHELL_PRINT_WARN("--date and --time required\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (!prv_parse_date(date_text, &datetime)) {
        WSH_SHELL_PRINT_WARN("Expected YYYY-MM-DD\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (!prv_parse_time(time_text, &datetime)) {
        WSH_SHELL_PRINT_WARN("Expected HH:MM:SS\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    set_result = app_clock_set(&datetime);
    if (set_result == APP_CLOCK_SET_INVALID_DATETIME) {
        WSH_SHELL_PRINT_WARN("Invalid date/time. See clock set --help\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (set_result != APP_CLOCK_SET_OK) {
        WSH_SHELL_PRINT_ERR("RTC write failed\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }

    if (!app_clock_get(&datetime)) {
        WSH_SHELL_PRINT_ERR("Clock set. Readback failed\n");

        return WSH_SHELL_RET_STATE_ERROR;
    }

    WSH_SHELL_PRINT_INFO("Clock updated\n");
    prv_print_datetime(&datetime);

    return WSH_SHELL_RET_STATE_SUCCESS;
}

static const WshShellCmd_t clock_set_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "set",
    .Descr = "Set calendar or RTC trim",
    .Options = clock_set_opts,
    .OptNum = WSH_SHELL_ARR_LEN(clock_set_opts),
    .Handler = prv_set_handler,
};

static const WshShellCmd_t* const clock_subcommands[] = {&clock_set_cmd};

const WshShellCmd_t app_cli_clock_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "clock",
    .Descr = "RTC status, date and time",
    .Options = app_cli_read_options,
    .OptNum = WSH_SHELL_ARR_LEN(app_cli_read_options),
    .Handler = prv_read_handler,
    .SubCmds = clock_subcommands,
    .SubCmdNum = WSH_SHELL_ARR_LEN(clock_subcommands),
};
