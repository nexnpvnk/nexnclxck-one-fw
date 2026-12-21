#include "app_main.h"

#include <stddef.h>

#include "app_alarm.h"
#include "app_bme280.h"
#include "app_cli.h"
#include "app_clock.h"
#include "app_config.h"
#include "app_display.h"
#include "app_hv.h"
#include "app_input.h"
#include "app_light.h"
#include "app_settings.h"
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

_Static_assert(
    APP_CFG_SOUND_FREQUENCY_HZ >= BSP_BUZZER_FREQ_MIN_HZ && APP_CFG_SOUND_FREQUENCY_HZ <= BSP_BUZZER_FREQ_MAX_HZ,
    "Application tones must fit the buzzer frequency range"
);
_Static_assert(
    APP_CFG_SOUND_ENABLED <= 1U && APP_CFG_SOUND_VOLUME_PERCENT <= BSP_BUZZER_VOLUME_MAX_PERCENT,
    "Invalid factory sound settings"
);
_Static_assert(
    APP_CFG_SOUND_DURATION_MS > 0U &&
        APP_CFG_SOUND_DURATION_MS <= APP_SOUND_MAX_DURATION_MS &&
        APP_CFG_SOUND_LONG_MS > 0U &&
        APP_CFG_SOUND_LONG_MS <= APP_SOUND_MAX_DURATION_MS &&
        APP_CFG_SOUND_STARTUP_MS > 0U &&
        APP_CFG_SOUND_STARTUP_MS <= APP_SOUND_MAX_DURATION_MS &&
        APP_CFG_SOUND_RESET_MS > 0U &&
        APP_CFG_SOUND_RESET_MS <= APP_SOUND_MAX_DURATION_MS,
    "Application tones must fit the sound timer range"
);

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

/**
 * \brief           Enable lighting only when all digit masks fit the installed LED chain
 */
static void prv_init_light(void) {
    const app_display_profile_t* profile = app_display_profile();
    const app_display_layout_t* layout = profile->layout;

    if (layout == NULL || layout->digit_count > APP_DISPLAY_MAX_DIGITS || profile->led_count > 16U) {
        return;
    }
    for (uint8_t idx = 0U; idx < layout->digit_count; ++idx) {
        if ((layout->digit_led_masks[idx] >> profile->led_count) != 0U) {
            return;
        }
    }
    (void)app_light_init(profile->led_count);
}

/**
 * \brief           Start the clock and service available applications in the foreground
 */
void app_main(void) {
    static WshShell_t shell;
    bool reset = app_input_reset_requested();
    bool console = bsp_uart_init() && shell_init(&shell) && app_cli_init(&shell);

    /* Logging is currently disabled. */
    (void)prv_logger_init;

    if (reset) {
        reset = bsp_settings_erase();
        if (console && reset) {
            WSH_SHELL_PRINT_INFO("Settings reset\n");
        } else if (console) {
            WSH_SHELL_PRINT_ERR("Reset failed\n");
        }
    }
    (void)app_input_init();
    if (bsp_buzzer_init() && bsp_buzzer_set_frequency(APP_CFG_SOUND_FREQUENCY_HZ)) {
        const app_sound_settings_t defaults = {
            .enabled = APP_CFG_SOUND_ENABLED,
            .volume_percent = APP_CFG_SOUND_VOLUME_PERCENT,
        };

        (void)app_sound_set_settings(&defaults);
    }
    prv_init_light();
    (void)app_hv_init();

    (void)app_display_init();
    app_settings_init();
    app_alarm_process();
    (void)app_ui_init(NULL);

    (void)bsp_i2c_init();
    if (!app_alarm_status()->night) {
        (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, reset ? APP_CFG_SOUND_RESET_MS : APP_CFG_SOUND_STARTUP_MS);
    }

    while (1) {
        bool power_ready = app_hv_process();
        bool display_enabled = app_display_process(power_ready);
        app_settings_result_t save;

        app_clock_process();
        app_alarm_process();
        app_input_process();
        app_sound_process();
        app_ui_process(display_enabled);
        app_bme280_process();
        bsp_i2c_process();
        if (console) {
#if APP_CLI_DEVICE_COMMANDS
            shell_process(&shell, app_cli_watch_cancel);
            /* Handle cancellation and commands before the next periodic CLI output. */
            app_cli_process(&shell);
#else
            shell_process(&shell, NULL);
#endif /* APP_CLI_DEVICE_COMMANDS */
        }
        save = app_settings_process();
        if (save != APP_SETTINGS_WAIT_LIGHT) {
            app_light_process();
        }
        if (save == APP_SETTINGS_FAILED && console) {
            WSH_SHELL_PRINT_ERR("Settings not saved\n");
        }
    }
}
