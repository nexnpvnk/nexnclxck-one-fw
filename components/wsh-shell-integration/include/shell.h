#ifndef SHELL_H
#define SHELL_H

#include <stdbool.h>

#include "wsh_shell.h"

#ifdef __cplusplus
extern "C" {
#endif

bool shell_init(WshShell_t* shell);
/* Run the optional callback before passing Ctrl+C to the shell. */
void shell_process(WshShell_t* shell, void (*cancel_handler)(void));

#ifdef __cplusplus
}
#endif

#endif /* SHELL_H */
