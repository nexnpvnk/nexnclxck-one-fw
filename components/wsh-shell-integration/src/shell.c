#include "shell.h"

#include <stddef.h>
#include <stdint.h>

#include "bsp_uart.h"
#include "wsh_shell.h"

#define SHELL_DEVICE_NAME "nexnclxck"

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

bool shell_init(WshShell_t* shell) {
    WSH_SHELL_RET_STATE_t ret;

    ret = WshShell_Init(shell, SHELL_DEVICE_NAME, NULL, NULL);

    if (ret != WSH_SHELL_RET_STATE_SUCCESS) {
        return false;
    }

    ret = WshShellUser_Attach(&shell->Users, shell_users, WSH_SHELL_ARR_LEN(shell_users), NULL);

    if (ret != WSH_SHELL_RET_STATE_SUCCESS) {
        return false;
    }

#if WSH_SHELL_HISTORY
    WshShellHistory_Init(&shell->HistoryIO, prv_shell_history_read, prv_shell_history_write);
#endif

    return true;
}

/**
 * \brief           Feed at most one line per foreground turn and reject interrupted input
 * \param[in,out]   shell: Board console
 * \param[in]       cancel_handler: Optional monitor cancellation callback
 */
void shell_process(WshShell_t* shell, void (*cancel_handler)(void)) {
    static uint8_t data[32];
    static uint8_t offset;
    static uint8_t count;
    static bool discard;

    bsp_uart_process();

    if (offset == count) {
        int32_t len = bsp_uart_read(data, sizeof(data));

        if (len == BSP_UART_RX_LOST) {
            discard = true;
            WSH_SHELL_PRINT_WARN("UART RX lost. Press Enter to resume.\n");
            WshShell_InsertChar(shell, WSH_SHELL_SYM_CANCEL);
        }
        if (len <= 0) {
            return;
        }
        offset = 0U;
        count = (uint8_t)len;
    }
    while (offset < count) {
        uint8_t byte = data[offset++];
        bool end = byte == WSH_SHELL_CHAR_CR || byte == WSH_SHELL_CHAR_LF;

        if (discard) {
            if (!end && byte != WSH_SHELL_SYM_CANCEL) {
                continue;
            }
            discard = false;
        }
        if (byte == WSH_SHELL_SYM_CANCEL && cancel_handler != NULL) {
            cancel_handler();
        }
        WshShell_InsertChar(shell, (WshShell_Char_t)byte);
        if (end) {
            break;
        }
    }
}
