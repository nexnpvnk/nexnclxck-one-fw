#ifndef APP_CLI_INFO_H
#define APP_CLI_INFO_H

#include "wsh_shell_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const WshShellCmd_t app_cli_info_cmd;
void app_cli_info_watch(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_CLI_INFO_H */
