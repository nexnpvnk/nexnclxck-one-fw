#include "shell.h"

#include <stddef.h>
#include <stdint.h>

#include "bsp_uart.h"
#include "wsh_shell.h"

#define SHELL_DEVICE_NAME "nexnclxck"

static WshShell_t shell;
static void (*cancel_handler)(void);

#if WSH_SHELL_HISTORY
static WshShellHistory_t shell_history;
#endif

static const WshShellUser_t shell_users[] = {
    {
        .Login = "admin",
        .Salt = "0123456789abcdef",
        .Hash = "475ecf47",
        .Groups = WSH_SHELL_CMD_GROUP_ALL,
        .Rights = WSH_SHELL_OPT_ACCESS_ANY | WSH_SHELL_OPT_ACCESS_ADMIN,
    },
};

#if WSH_SHELL_HISTORY
static WshShellHistory_t prv_shell_history_read(void) {
    return shell_history;
}

static void prv_shell_history_write(WshShellHistory_t history) {
    shell_history = history;
}
#endif

bool shell_init(void) {
    WSH_SHELL_RET_STATE_t ret;

    ret = WshShell_Init(&shell, SHELL_DEVICE_NAME, NULL, NULL);

    if (ret != WSH_SHELL_RET_STATE_SUCCESS) {
        return false;
    }

    ret = WshShellUser_Attach(&shell.Users, shell_users, WSH_SHELL_ARR_LEN(shell_users), NULL);

    if (ret != WSH_SHELL_RET_STATE_SUCCESS) {
        return false;
    }

#if WSH_SHELL_HISTORY
    WshShellHistory_Init(&shell.HistoryIO, prv_shell_history_read, prv_shell_history_write);
#endif

    return true;
}

void shell_process(void) {
    uint8_t data[32];
    int len;

    bsp_uart_process();

    /* Bound each foreground turn so transport deadlines/completions progress. */
    if ((len = bsp_uart_read(data, sizeof(data))) > 0) {
        for (int i = 0; i < len; ++i) {
            if (data[i] == WSH_SHELL_SYM_CANCEL && cancel_handler != NULL) {
                cancel_handler();
            }
            WshShell_InsertChar(&shell, (WshShell_Char_t)data[i]);
        }
    }
}

void shell_set_cancel_handler(void (*handler)(void)) {
    cancel_handler = handler;
}

bool shell_commands_attach(const WshShellCmd_t* commands[], WshShell_Size_t count) {
    return WshShellCmd_Attach(&shell.Commands, commands, count) == WSH_SHELL_RET_STATE_SUCCESS;
}
