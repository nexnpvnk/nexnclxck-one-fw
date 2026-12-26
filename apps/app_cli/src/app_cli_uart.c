/**
 * \file            app_cli_uart.c
 * \brief           Console receive diagnostics
 */

/* SPDX-License-Identifier: Apache-2.0 */

#include "app_cli_uart.h"

#include "app_cli_args.h"
#include "bsp_uart.h"
#include "wsh_shell.h"

/**
 * \brief           Report receive losses detected by the console transport
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_uart_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_cli_args_result_t result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);
    bsp_uart_rx_stats_t stats;

    if (result != APP_CLI_ARGS_READY) {
        return result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    stats = bsp_uart_rx_stats();
    WSH_SHELL_PRINT_SYS(
        "RX overflows : %lu\n"
        "UART errors  : %lu\n"
        "DMA errors   : %lu\n",
        (unsigned long)stats.overflows,
        (unsigned long)stats.uart_errors,
        (unsigned long)stats.dma_errors
    );
    return WSH_SHELL_RET_STATE_SUCCESS;
}

const WshShellCmd_t app_cli_uart_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_LOW_LEVEL,
    .Name = "uart",
    .Descr = "Show UART receive errors since boot",
    .Options = app_cli_read_options,
    .OptNum = WSH_SHELL_ARR_LEN(app_cli_read_options),
    .Handler = prv_uart_handler,
};
