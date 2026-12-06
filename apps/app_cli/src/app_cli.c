#include <stddef.h>
#include <stdint.h>

#include "app_cli.h"

#include "app_cli_args.h"
#include "app_cli_bme280.h"
#include "app_cli_buzzer.h"
#include "app_cli_clock.h"
#include "app_cli_display.h"
#include "app_cli_hv.h"
#include "app_cli_light.h"
#include "bsp_time.h"
#include "shell.h"
#include "wsh_shell.h"

static const WshShellCmd_t* app_cli_commands[] = {
    &app_cli_clock_cmd,
    &app_cli_bme280_cmd,
    &app_cli_buzzer_cmd,
    &app_cli_hv_cmd,
    &app_cli_display_cmd,
    &app_cli_light_cmd,
};

static struct {
    WshShell_t* console;
    app_cli_watch_t source;
    uint32_t last_print_ms;
} watch;

static void prv_cancel(void) {
    watch.console = NULL;
}

static const char* prv_watch_name(app_cli_watch_t source) {
    return source == APP_CLI_WATCH_HV ? "HV" : "BME280";
}

void app_cli_watch_start(app_cli_watch_t source, void* ctx) {
    if (watch.console != NULL && watch.source != source) {
        WSH_SHELL_PRINT_INFO("%s monitor replaced by %s\n", prv_watch_name(watch.source), prv_watch_name(source));
    }
    watch.console = ctx;
    watch.source = source;
    watch.last_print_ms = bsp_time_ms();
    WSH_SHELL_PRINT_SYS("%s watch; Ctrl+C to stop output\n", prv_watch_name(source));
}

bool app_cli_init(void) {
    if (!shell_commands_attach(app_cli_commands, WSH_SHELL_ARR_LEN(app_cli_commands))) {
        return false;
    }
    shell_set_cancel_handler(prv_cancel);
    return true;
}

void app_cli_process(void) {
    if (watch.console == NULL) {
        return;
    }
    WshShell_t* console = watch.console;
    if (!WshShell_IsAuth(console) || console->Interact.Handler != NULL) {
        prv_cancel();
        return;
    }
    uint32_t now = bsp_time_ms();
    if ((uint32_t)(now - watch.last_print_ms) < 1000U) {
        return;
    }
    watch.last_print_ms = now;

    WSH_SHELL_PRINT("\r\033[2K");
    bool available = watch.source == APP_CLI_WATCH_HV ? app_cli_hv_watch_print() : app_cli_bme280_watch_print();
    if (!available) {
        WSH_SHELL_PRINT_ERR("%s monitor stopped: status unavailable\n", prv_watch_name(watch.source));
        prv_cancel();
    }
    /* Background output needs to preserve the editor cursor. The shell's
     * RefreshConsoleFromInterBuff resets it to the end of the input. */
    WSH_SHELL_PRINT("%s", console->PS1);
    WshShellIO_PrintInterBuff(&console->CommandLine);
    if (console->CommandLine.Len > console->CommandLine.CursorPos) {
        WSH_SHELL_PRINT("\033[%uD", (unsigned)(console->CommandLine.Len - console->CommandLine.CursorPos));
    }
}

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
                help = true;
                break;
            case WSH_SHELL_OPTION_STR:
            case WSH_SHELL_OPTION_WO_PARAM:
                if (values == NULL || opt.Option->ID >= value_count) {
                    return APP_CLI_ARGS_ERROR;
                }
                if (values[opt.Option->ID] != NULL) {
                    WSH_SHELL_PRINT_WARN("Specify %s only once\n", opt.Option->LongName);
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
        return APP_CLI_ARGS_HELP;
    }
    return APP_CLI_ARGS_READY;
}

/**
 * \brief           Read an optional decimal argument and report invalid input
 * \param[in]       text: Argument text, or `NULL` if the option was omitted.
 * \param[in]       option: Option name reported in diagnostics.
 * \param[in]       minimum: Smallest permitted value.
 * \param[in]       maximum: Largest permitted value.
 * \param[out]      value: Parsed value, left unchanged if omitted or invalid.
 * \return          `true` if the option is absent or valid, otherwise `false`.
 */
bool app_cli_read_optional_decimal(
    const char* text,
    const char* option,
    uint32_t minimum,
    uint32_t maximum,
    uint32_t* value
) {
    uint32_t parsed = 0U;
    uint32_t cutoff;
    uint32_t last_digit;
    bool too_large = false;

    if (text == NULL) {
        return true;
    }
    if (option == NULL || value == NULL) {
        return false;
    }
    cutoff = maximum / 10U;
    last_digit = maximum % 10U;
    do {
        uint32_t digit = (uint32_t)(*text - '0');

        if (digit > 9U) {
            WSH_SHELL_PRINT_WARN("%s: expected an unsigned decimal integer\n", option);
            return false;
        }
        if (too_large || parsed > cutoff || (parsed == cutoff && digit > last_digit)) {
            /* Keep checking syntax even after the value exceeds the limit. */
            too_large = true;
        } else {
            parsed = parsed * 10U + digit;
        }
        ++text;
    } while (*text != '\0');

    if (too_large || parsed < minimum) {
        WSH_SHELL_PRINT_WARN("%s: expected %lu..%lu\n", option, (unsigned long)minimum, (unsigned long)maximum);
        return false;
    }
    *value = parsed;
    return true;
}
