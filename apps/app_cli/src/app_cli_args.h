/**
 * \file            app_cli_args.h
 * \brief           Shared argument collection and validation for application commands
 */

/* SPDX-License-Identifier: Apache-2.0 */

#ifndef APP_CLI_ARGS_H
#define APP_CLI_ARGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wsh_shell_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * \brief           Outcome of collecting command arguments
 */
typedef enum {
    APP_CLI_ARGS_READY, /* Arguments collected; the handler may validate and apply them. */
    APP_CLI_ARGS_HELP,  /* Help printed; the handler must return success without applying changes. */
    APP_CLI_ARGS_ERROR, /* Invalid input; the handler must return a parameter error. */
} app_cli_args_result_t;

/* IDs for the shared tables. Only the watch table accepts a flag. */
enum { APP_CLI_OPT_DEFAULT, APP_CLI_OPT_HELP, APP_CLI_OPT_WATCH, APP_CLI_OPT_END };

extern const WshShellOption_t app_cli_read_options[3];
extern const WshShellOption_t app_cli_action_options[3];
#if APP_CLI_DEVICE_COMMANDS
extern const WshShellOption_t app_cli_watch_options[4];
#endif /* APP_CLI_DEVICE_COMMANDS */

/* Values are borrowed argv pointers indexed by option ID, valid only on READY.
 * Absent options are NULL; flags point to their token, strings and enums to their
 * raw value. Handlers validate values before applying changes.
 * Pass NULL and zero capacity for commands accepting only the default and help. */
app_cli_args_result_t app_cli_collect_args(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx,
    const char* values[],
    size_t value_count
);

/* Exact match in a shell enum. Use current when text is NULL and UINT8_MAX
 * when no matching index fits in the result. */
uint8_t app_cli_enum_index(const WshShellOptionEnum_t* choices, const char* text, uint8_t current);

/* Option and value must be provided. A missing text leaves value unchanged. */
bool app_cli_read_optional_decimal(
    const char* text,
    const char* option,
    uint32_t minimum,
    uint32_t maximum,
    uint32_t* value
);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* APP_CLI_ARGS_H */
