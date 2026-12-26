/**
 * \file            app_cli_ldr.c
 * \brief           GL5528 snapshot and live monitor
 */

#include "app_cli_ldr.h"

#include "app_cli.h"
#include "app_cli_args.h"
#include "bsp_ldr.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_WATCH, OPT_END };

static const WshShellOption_t options[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show ambient light")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_WATCH,
     WSH_SHELL_OPT_WO_PARAM(WSH_SHELL_OPT_ACCESS_READ, "-w", "--watch", "Update every 200 ms. Ctrl+C to stop")},
    {OPT_END, WSH_SHELL_OPT_END()},
};

/**
 * \brief           Print a snapshot without initiating a conversion
 * \param[in]       elapsed_ms: Unused because the ADC runs independently of the monitor
 * \return          Output status for the shared CLI monitor
 */
static app_cli_watch_result_t prv_watch_update(uint32_t elapsed_ms) {
    bsp_ldr_reading_t reading;

    (void)elapsed_ms;
    if (!bsp_ldr_get(&reading)) {
        return APP_CLI_WATCH_WAITING;
    }
    WSH_SHELL_PRINT_SYS(
        "ADC: %u | Avg: %u | PA1: %u mV | Light: %u.%01u %%\n",
        (unsigned)reading.raw,
        (unsigned)reading.mean,
        (unsigned)reading.voltage_mv,
        (unsigned)(reading.light_permille / 10U),
        (unsigned)(reading.light_permille % 10U)
    );
    return APP_CLI_WATCH_PRINTED;
}

static const app_cli_watch_t ldr_watch = {
    .name = "LDR",
    .interval_ms = 200U,
    .update = prv_watch_update,
};

/**
 * \brief           Handle a single reading or start the periodic monitor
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
    app_cli_args_result_t result;
    const char* values[OPT_END];

    result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (result != APP_CLI_ARGS_READY) {
        return result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (values[OPT_WATCH] != NULL) {
        app_cli_watch_start(&ldr_watch);
    }
    if (prv_watch_update(0U) == APP_CLI_WATCH_WAITING) {
        WSH_SHELL_PRINT_WARN("LDR readings unavailable\n");
        if (values[OPT_WATCH] == NULL) {
            return WSH_SHELL_RET_STATE_ERROR;
        }
    }
    return WSH_SHELL_RET_STATE_SUCCESS;
}

const WshShellCmd_t app_cli_ldr_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_LOW_LEVEL,
    .Name = "ldr",
    .Descr = "Show or monitor relative ambient light (GL5528)",
    .Options = options,
    .OptNum = WSH_SHELL_ARR_LEN(options),
    .Handler = prv_handler,
};
