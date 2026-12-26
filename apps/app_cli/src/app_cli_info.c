#include "app_cli_info.h"

#include "app_cli.h"
#include "app_cli_args.h"
#include "bsp_board.h"
#include "firmware_version.h"
#include "wsh_shell.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_WATCH, OPT_END };

static const WshShellOption_t options[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show device information")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_WATCH,
     WSH_SHELL_OPT_WO_PARAM(WSH_SHELL_OPT_ACCESS_READ, "-w", "--watch", "Live dashboard (100 ms, Ctrl+C to stop)")},
    {OPT_END, WSH_SHELL_OPT_END()},
};

/**
 * \brief           Print device identity and firmware revision
 * \param[in]       shell: Authenticated console
 */
static void prv_print_identity(const WshShell_t* shell) {
    static const char hex[] = "0123456789ABCDEF";

    uint8_t uid[BSP_BOARD_UID_SIZE];
    char serial[BSP_BOARD_UID_SIZE * 2U + 1U];

    bsp_board_get_uid(uid);

    for (size_t idx = 0U; idx < sizeof(uid); ++idx) {
        serial[idx * 2U] = hex[uid[idx] >> 4U];
        serial[idx * 2U + 1U] = hex[uid[idx] & 0x0FU];
    }

    serial[sizeof(serial) - 1U] = '\0';

    WSH_SHELL_PRINT_SYS(
        "Device       : %s\n"
        "MCU          : %s\n"
        "Serial (UID) : %s\n"
        "Firmware     : " FW_VERSION_STRING "\n"
        "Git          : " FW_GIT_REVISION "\n"
        "Hardware     : n/a\n",
        shell->DeviceName,
        BSP_BOARD_MCU_NAME,
        serial
    );
}

/**
 * \brief           Print the identity or start the dashboard after argument validation
 * \param[in]       cmd: Shell command descriptor
 * \param[in]       argc: Number of arguments
 * \param[in]       argv: Command arguments
 * \param[in]       ctx: Shell instance
 * \return          Shell command status
 */
static WSH_SHELL_RET_STATE_t prv_info_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_cli_args_result_t args_result;
    const char* values[OPT_END];

    args_result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));

    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (values[OPT_WATCH] != NULL) {
        app_cli_info_watch();
    } else {
        prv_print_identity(ctx);
    }
    return WSH_SHELL_RET_STATE_SUCCESS;
}

const WshShellCmd_t app_cli_info_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "info",
    .Descr = "Show device information or monitor the clock",
    .Options = options,
    .OptNum = WSH_SHELL_ARR_LEN(options),
    .Handler = prv_info_handler,
};
