#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "app_cli.h"

#include "app_cli_args.h"
#include "app_cli_clock.h"
#include "app_cli_display.h"
#include "app_cli_info.h"
#include "app_cli_ldr.h"
#include "app_cli_light.h"
#include "bsp_time.h"
#include "bsp_uart.h"
#include "wsh_shell.h"

#if APP_CLI_DEVICE_COMMANDS
#include "app_cli_bme280.h"
#include "app_cli_buzzer.h"
#include "app_cli_hv.h"
#endif /* APP_CLI_DEVICE_COMMANDS */

#define APP_CLI_WATCH_INTERVAL_MS 1000U

const WshShellOption_t app_cli_read_options[] = {
    {APP_CLI_OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show status")},
    {APP_CLI_OPT_HELP, WSH_SHELL_OPT_HELP()},
    {APP_CLI_OPT_END, WSH_SHELL_OPT_END()},
};

const WshShellOption_t app_cli_action_options[] = {
    {APP_CLI_OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Run command")},
    {APP_CLI_OPT_HELP, WSH_SHELL_OPT_HELP()},
    {APP_CLI_OPT_END, WSH_SHELL_OPT_END()},
};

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

static const WshShellCmd_t uart_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_LOW_LEVEL,
    .Name = "uart",
    .Descr = "Show UART receive errors since boot",
    .Options = app_cli_read_options,
    .OptNum = WSH_SHELL_ARR_LEN(app_cli_read_options),
    .Handler = prv_uart_handler,
};

static const WshShellCmd_t* app_cli_commands[] = {
    &app_cli_info_cmd,
    &app_cli_clock_cmd,
#if APP_CLI_DEVICE_COMMANDS
    &app_cli_bme280_cmd,
    &app_cli_buzzer_cmd,
    &app_cli_hv_cmd,
#endif /* APP_CLI_DEVICE_COMMANDS */
    &app_cli_display_cmd,
    &app_cli_ldr_cmd,
    &app_cli_light_cmd,
    &uart_cmd,
};

#if WSH_SHELL_AUTOCOMPLETE
_Static_assert(
    WSH_SHELL_ARR_LEN(app_cli_commands) + 1U <= WSH_SHELL_AUTOCOMPLETE_MAX_CANDIDATES,
    "Autocomplete must fit all root commands plus the built-in wsh command"
);
#endif /* WSH_SHELL_AUTOCOMPLETE */

bool app_cli_init(WshShell_t* shell) {
    return WshShellCmd_Attach(&shell->Commands, app_cli_commands, WSH_SHELL_ARR_LEN(app_cli_commands)) ==
           WSH_SHELL_RET_STATE_SUCCESS;
}

static struct {
    const app_cli_watch_t* source;
    const app_cli_watch_t* once;
    uint32_t last_update_ms;
    bool waiting;
} watch;

/** \brief           Stop periodic output and discard any outstanding single read */
void app_cli_watch_cancel(void) {
    watch.source = NULL;
    watch.once = NULL;
}

/**
 * \brief           Schedule a single asynchronous response without replacing the active monitor
 * \param[in]       source: Static descriptor for the requested output
 */
void app_cli_watch_once(const app_cli_watch_t* source) {
    if (source != NULL && source->pending != NULL && source->update != NULL && source->name != NULL) {
        watch.once = source;
    }
}

/**
 * \brief           Start or replace the active periodic monitor
 * \param[in]       source: Prepared monitor descriptor with static lifetime.
 */
void app_cli_watch_start(const app_cli_watch_t* source) {
    if (source == NULL || source->update == NULL || source->name == NULL) {
        return;
    }
    if (watch.source != NULL && watch.source != source) {
        WSH_SHELL_PRINT_INFO("%s monitor replaced by %s\n", watch.source->name, source->name);
    }
    watch.source = source;
    watch.last_update_ms = bsp_time_ms();
    /* Synchronous sources already print the initial status in their handler. */
    watch.waiting = source->pending != NULL;
    WSH_SHELL_PRINT_SYS("%s watch\n", source->name);
}

/**
 * \brief           Print at most one monitor update per foreground turn
 * \param[in]       shell: Initialized shell whose pending input and cursor are preserved.
 */
void app_cli_process(const WshShell_t* shell) {
    const app_cli_watch_t* source;
    const WshShellIO_CommandLine_t* command_line = &shell->CommandLine;
    uint32_t elapsed_ms = 0U;

    if (watch.source == NULL && watch.once == NULL) {
        return;
    }
    if (!WshShell_IsAuth(shell) || shell->Interact.Handler != NULL) {
        app_cli_watch_cancel();
        return;
    }
    if (watch.once != NULL && !watch.once->pending()) {
        source = watch.once;
        watch.once = NULL;
    } else {
        uint32_t now = bsp_time_ms();
        uint32_t interval_ms;

        source = watch.source;
        if (source == NULL) {
            return;
        }
        interval_ms = source->interval_ms != 0U ? source->interval_ms : APP_CLI_WATCH_INTERVAL_MS;
        if (!watch.waiting && now - watch.last_update_ms < interval_ms) {
            return;
        }
        if (!watch.waiting) {
            elapsed_ms = now - watch.last_update_ms;
            watch.last_update_ms = now;
        }
        watch.waiting = source->pending != NULL && source->pending();
        if (watch.waiting) {
            return;
        }
    }

    WSH_SHELL_PRINT("\r\033[2K");
    switch (source->update(elapsed_ms)) {
        case APP_CLI_WATCH_PRINTED:
            break;
        case APP_CLI_WATCH_WAITING:
            WSH_SHELL_PRINT_WARN("%s readings unavailable\n", source->name);
            break;
        case APP_CLI_WATCH_UNAVAILABLE:
        default:
            WSH_SHELL_PRINT_ERR("%s monitor stopped. Status unavailable\n", source->name);
            if (source == watch.source) {
                watch.source = NULL;
            }
            break;
    }
    /* RefreshConsoleFromInterBuff moves the cursor to the end of the input. */
    WSH_SHELL_PRINT("%s", shell->PS1);
    WshShellIO_PrintInterBuff(command_line);
    if (command_line->Len > command_line->CursorPos) {
        WSH_SHELL_PRINT("\033[%uD", (unsigned)(command_line->Len - command_line->CursorPos));
    }
}

#if WSH_SHELL_CMD_PRINT_OPT_OVERVIEW
/**
 * \brief           List enum choices that the standard options overview omits
 * \param[in]       cmd: Registered command whose options are being described.
 */
static void prv_print_enum_choices(const WshShellCmd_t* cmd) {
    const WshShellOption_t* option;
    const WshShellOptionEnum_t* choices;

    for (WshShell_Size_t idx = 0U; idx < cmd->OptNum; ++idx) {
        option = &cmd->Options[idx];
        choices = option->Enum;
        if (option->Type != WSH_SHELL_OPTION_ENUM || choices == NULL || choices->Count == 0U) {
            continue;
        }
        WSH_SHELL_PRINT_SYS("%s choices:", option->LongName);
        for (WshShell_Size_t choice = 0U; choice < choices->Count; ++choice) {
            WSH_SHELL_PRINT(" %s", choices->Values[choice]);
        }
        WSH_SHELL_PRINT("\n");
    }
}
#endif /* WSH_SHELL_CMD_PRINT_OPT_OVERVIEW */

/**
 * \brief           Collect raw arguments using the shell parser and application duplicate/help policy
 * \param[in]       cmd: Command descriptor; its shell option table is the sole syntax definition
 * \param[in]       argc: Argument count, including the command name
 * \param[in]       argv: Argument vector owned by the shell
 * \param[in]       ctx: Shell context supplied to the command handler
 * \param[out]      values: Option-ID-indexed pointers, or `NULL` when only default/help are accepted
 * \param[in]       value_count: Capacity of `values`, or zero with `NULL`
 * \return          A member of \ref app_cli_args_result_t
 */
app_cli_args_result_t app_cli_collect_args(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx,
    const char* values[],
    size_t value_count
) {
    WshShell_t* shell = ctx;
    WshShell_Size_t pos = 0U;
    bool help = false;

    if (cmd == NULL || argc == 0U || argv == NULL || shell == NULL || (values == NULL && value_count > 0U)) {
        return APP_CLI_ARGS_ERROR;
    }
    if (!WshShell_IsAuth(shell)) {
        return APP_CLI_ARGS_ERROR;
    }
    for (size_t idx = 0U; idx < value_count; ++idx) {
        values[idx] = NULL;
    }
    while (pos < argc) {
        WshShellOption_Ctx_t opt = WshShellCmd_ParseOpt(cmd, argc, argv, shell->CurrUser->Rights, &pos);

        if (opt.Option == NULL || opt.ParseError) {
            return APP_CLI_ARGS_ERROR;
        }
        switch (opt.Option->Type) {
            case WSH_SHELL_OPTION_NO:
                break;
            case WSH_SHELL_OPTION_HELP:
                if (help) {
                    WSH_SHELL_PRINT_WARN("%s may only be specified once\n", opt.Option->LongName);
                    return APP_CLI_ARGS_ERROR;
                }
                help = true;
                break;
            case WSH_SHELL_OPTION_STR:
            case WSH_SHELL_OPTION_ENUM:
            case WSH_SHELL_OPTION_WO_PARAM:
                if (values == NULL || opt.Option->ID >= value_count) {
                    return APP_CLI_ARGS_ERROR;
                }
                if (values[opt.Option->ID] != NULL) {
                    WSH_SHELL_PRINT_WARN("%s may only be specified once\n", opt.Option->LongName);
                    return APP_CLI_ARGS_ERROR;
                }
                /* ParseOpt already checked argument availability and access rights. */
                values[opt.Option->ID] = argv[opt.TokenPos + opt.Option->ArgNum];
                break;
            default:
                return APP_CLI_ARGS_ERROR;
        }
    }
    /* Finish syntax/duplicate checks even after --help, but leave value validation to the handler. */
    if (help) {
        WshShellCmd_PrintOptionsOverview(cmd);
#if WSH_SHELL_CMD_PRINT_OPT_OVERVIEW
        prv_print_enum_choices(cmd);
#endif /* WSH_SHELL_CMD_PRINT_OPT_OVERVIEW */
        return APP_CLI_ARGS_HELP;
    }
    return APP_CLI_ARGS_READY;
}

/**
 * \brief           Resolve an optional choice using the same metadata as help and completion
 * \param[in]       option: Enum option descriptor
 * \param[in]       text: Argument or NULL if omitted
 * \param[out]      value: Choice index, unchanged if omitted or invalid
 * \return          True for an omitted or recognized choice
 */
bool app_cli_read_optional_enum(const WshShellOption_t* option, const char* text, uint8_t* value) {
    if (text == NULL) {
        return true;
    }
    for (size_t idx = 0U; idx < option->Enum->Count && idx < UINT8_MAX; ++idx) {
        if (strcmp(option->Enum->Values[idx], text) == 0) {
            *value = (uint8_t)idx;
            return true;
        }
    }
    WSH_SHELL_PRINT_WARN("Invalid %s value '%s'\n", option->LongName, text);
    return false;
}

/**
 * \brief           Parse unsigned decimal digits without accepting signs, prefixes or overflow
 * \param[in]       text: Non-null string of decimal digits
 * \param[in]       maximum: Largest permitted magnitude
 * \param[out]      value: Parsed magnitude on success
 * \return          True for a nonempty string within the limit
 */
bool app_cli_parse_decimal(const char* text, uint32_t maximum, uint32_t* value) {
    uint32_t parsed = 0U;
    uint32_t cutoff = maximum / 10U;
    uint32_t last_digit = maximum % 10U;

    do {
        uint32_t digit = (uint32_t)(*text - '0');

        if (digit > 9U || parsed > cutoff || (parsed == cutoff && digit > last_digit)) {
            return false;
        }
        parsed = parsed * 10U + digit;
        ++text;
    } while (*text != '\0');
    *value = parsed;
    return true;
}

/**
 * \brief           Validate an optional decimal argument and report its accepted range
 * \param[in]       text: Argument or NULL if omitted
 * \param[in]       option: Option name reported in diagnostics
 * \param[in]       minimum: Smallest permitted value
 * \param[in]       maximum: Largest permitted value
 * \param[out]      value: Destination, unchanged if omitted or invalid
 * \return          True for an omitted or valid argument
 */
bool app_cli_read_optional_decimal(
    const char* text,
    const char* option,
    uint32_t minimum,
    uint32_t maximum,
    uint32_t* value
) {
    uint32_t parsed;

    if (text == NULL) {
        return true;
    }
    if (!app_cli_parse_decimal(text, maximum, &parsed) || parsed < minimum) {
        WSH_SHELL_PRINT_WARN("%s expects %lu..%lu\n", option, (unsigned long)minimum, (unsigned long)maximum);
        return false;
    }
    *value = parsed;
    return true;
}
