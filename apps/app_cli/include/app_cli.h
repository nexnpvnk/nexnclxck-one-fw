#ifndef APP_CLI_H
#define APP_CLI_H

#include <stdbool.h>
#include <stdint.h>

#include "wsh_shell.h"

#ifdef __cplusplus
extern "C" {
#endif

bool app_cli_init(WshShell_t* shell);

void app_cli_process(const WshShell_t* shell);

typedef enum {
    APP_CLI_WATCH_PRINTED,     /* The callback printed the current sample. */
    APP_CLI_WATCH_MORE,        /* Continue a fixed panel on the next foreground turn. */
    APP_CLI_WATCH_WAITING,     /* Data is temporarily unavailable; keep the monitor active. */
    APP_CLI_WATCH_UNAVAILABLE, /* Stop the monitor. */
} app_cli_watch_result_t;

typedef struct {
    const char* name;
    uint16_t interval_ms;  /* Zero selects the default one-second interval. */
    bool (*pending)(void); /* Optional. Request a sample and defer output while it is pending. */
    app_cli_watch_result_t (*update)(uint32_t elapsed_ms);
    uint8_t rows; /* Nonzero reserves a fixed panel above the prompt for periodic output. */
} app_cli_watch_t;

/* One active monitor and one outstanding single read. Sources have static lifetime. */
void app_cli_watch_start(const app_cli_watch_t* source);
void app_cli_watch_once(const app_cli_watch_t* source);
void app_cli_watch_cancel(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_CLI_H */
