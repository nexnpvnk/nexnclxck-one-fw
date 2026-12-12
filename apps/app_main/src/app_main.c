#include "app_main.h"

#include <stddef.h>

#include "app_bme280.h"
#include "app_cli.h"
#include "app_display.h"
#include "app_hv.h"
#include "app_input.h"
#include "app_light.h"
#include "app_sound.h"
#include "app_ui.h"

#include "bsp_buzzer.h"
#include "bsp_i2c.h"
#include "bsp_settings.h"
#include "bsp_time.h"
#include "bsp_uart.h"

#include "shell.h"
#include "ulog.h"
#include "ulog_syslog.h"

#define TAG "main"

static void prv_logger_prefix(ulog_event* event, char* buffer, size_t size) {
    static uint32_t message_id;
    (void)event;

    (void)snprintf(buffer, size, "+%lums | %03lu | ", (unsigned long)bsp_time_ms(), (unsigned long)message_id++);
}

static bool prv_logger_init(void) {
    static const char* const topics[] = {
        "main",
        "input",
    };

    if (ulog_syslog_enable() != ULOG_STATUS_OK) {
        return false;
    }

    if (ulog_prefix_set_fn(prv_logger_prefix) != ULOG_STATUS_OK) {
        return false;
    }

    if (ulog_output_level_set(ULOG_OUTPUT_STDOUT, ULOG_SYSLOG_DEBUG) != ULOG_STATUS_OK) {
        return false;
    }

    for (size_t idx = 0; idx < sizeof(topics) / sizeof(topics[0]); ++idx) {
        if (ulog_topic_add(topics[idx], ULOG_OUTPUT_ALL, ULOG_SYSLOG_DEBUG) == ULOG_TOPIC_ID_INVALID) {
            return false;
        }
    }

    return true;
}

void app_main(void) {
    static WshShell_t shell;
    bool reset = app_input_reset_requested();

    /* Bring up the console before optional peripherals. */
    if (!bsp_uart_init()) {
        while (1) {}
    }

    // Temporally unused logs
    (void)prv_logger_init;

    if (!shell_init(&shell)) {
        while (1) {}
    }

    if (reset) {
        reset = bsp_settings_erase();
        if (reset) {
            WSH_SHELL_PRINT_INFO("Settings reset\n");
        } else {
            WSH_SHELL_PRINT_ERR("Reset failed\n");
        }
    }
    (void)app_input_init();
    (void)bsp_buzzer_init();
    (void)app_light_init(app_display_profile()->led_count);
    (void)app_hv_init();

    if (app_display_init()) {
        (void)app_ui_init(NULL);
    }

    if (!app_cli_init(&shell)) {
        while (1) {}
    }

    (void)bsp_i2c_init();
    if (!app_ui_is_night()) {
        (void)app_sound_beep(2800U, reset ? 500U : 100U);
    }

    while (1) {
        bool power_ready = app_hv_process();
        bool display_enabled = app_display_process(power_ready);

        app_input_process();
        app_light_process();
        app_sound_process();
        app_ui_process(display_enabled);
        app_bme280_process();
        bsp_i2c_process();
#if APP_CLI_DEVICE_COMMANDS
        shell_process(&shell, app_cli_watch_cancel);
        /* Handle cancellation and commands before the next periodic CLI output. */
        app_cli_process(&shell);
#else
        shell_process(&shell, NULL);
#endif /* APP_CLI_DEVICE_COMMANDS */
        if (!app_ui_save_pending()) {
            WSH_SHELL_PRINT_ERR("Settings not saved\n");
        }
    }
}
