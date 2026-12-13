#include "app_cli_info.h"

#include "app_cli_args.h"
#include "bsp_board.h"
#include "firmware_version.h"
#include "wsh_shell.h"

/**
 * \brief           Print device identity and firmware revision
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
    app_cli_args_result_t args_result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);

    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    const WshShell_t* shell = ctx;
    static const char hex[] = "0123456789ABCDEF";

    uint8_t uid[BSP_BOARD_UID_SIZE];
    char serial[BSP_BOARD_UID_SIZE * 2U + 1U];

    bsp_board_get_uid(uid);

    for (size_t i = 0U; i < sizeof(uid); ++i) {
        serial[i * 2U + 0U] = hex[uid[i] >> 4U];
        serial[i * 2U + 1U] = hex[uid[i] & 0x0FU];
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

    return WSH_SHELL_RET_STATE_SUCCESS;
}

const WshShellCmd_t app_cli_info_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "info",
    .Descr = "Show device information",
    .Options = app_cli_read_options,
    .OptNum = WSH_SHELL_ARR_LEN(app_cli_read_options),
    .Handler = prv_info_handler,
};
