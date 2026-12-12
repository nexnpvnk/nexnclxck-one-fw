#include "app_cli_bme280.h"
#include "app_bme280.h"
#include "app_cli.h"
#include "app_cli_args.h"

/**
 * \brief           Print the latest saved sensor readings
 * \return          `true` if a sample was printed, otherwise `false`.
 */
static bool prv_print_readings(void) {
    app_bme280_readings_t readings;
    if (!app_bme280_get(&readings)) {
        return false;
    }

    int32_t temperature_centi = readings.temperature_centi_c;
    uint32_t magnitude = temperature_centi < 0 ? 0U - (uint32_t)temperature_centi : (uint32_t)temperature_centi;
    /* Round Pa * 100 to integer mmHg, matching the display. */
    uint32_t pressure_mmhg = (readings.pressure_centi_pa * 10U + 66661U) / 133322U;
    uint32_t humidity_centi = readings.humidity_centi_percent;
    WSH_SHELL_PRINT_SYS(
        "BME280 | T: %s%lu.%02lu C | P: %lu mmHg | RH: %lu.%02lu %%\n",
        temperature_centi < 0 ? "-" : "",
        (unsigned long)(magnitude / 100U),
        (unsigned long)(magnitude % 100U),
        (unsigned long)pressure_mmhg,
        (unsigned long)(humidity_centi / 100U),
        (unsigned long)(humidity_centi % 100U)
    );
    return true;
}

/**
 * \brief           Print an update or keep waiting for a sensor sample
 * \param[in]       elapsed_ms: Time since the prior update, unused.
 * \return          Monitor result.
 */
static app_cli_watch_result_t prv_watch_update(uint32_t elapsed_ms) {
    (void)elapsed_ms;
    return prv_print_readings() ? APP_CLI_WATCH_PRINTED : APP_CLI_WATCH_WAITING;
}

static const app_cli_watch_t bme280_watch = {
    .name = "BME280",
    .update = prv_watch_update,
};

/**
 * \brief           Show BME280 readings or start monitoring after validating command syntax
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
    app_cli_args_result_t args_result;
    const char* values[APP_CLI_OPT_END];

    args_result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (values[APP_CLI_OPT_WATCH] != NULL) {
        app_cli_watch_start(&bme280_watch);
    }
    if (!prv_print_readings()) {
        WSH_SHELL_PRINT_WARN("BME280: readings unavailable\n");
    }
    return WSH_SHELL_RET_STATE_SUCCESS;
}

const WshShellCmd_t app_cli_bme280_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_LOW_LEVEL,
    .Name = "bme280",
    .Descr = "Temperature, pressure and humidity",
    .Options = app_cli_watch_options,
    .OptNum = WSH_SHELL_ARR_LEN(app_cli_watch_options),
    .Handler = prv_read_handler,
};
