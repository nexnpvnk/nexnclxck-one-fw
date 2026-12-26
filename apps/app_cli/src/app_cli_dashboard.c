/**
 * \file            app_cli_dashboard.c
 * \brief           Read-only clock dashboard for the info monitor
 */

/* SPDX-License-Identifier: Apache-2.0 */

#include "app_cli_info.h"

#include "app_alarm.h"
#include "app_bme280.h"
#include "app_cli.h"
#include "app_clock.h"
#include "app_display.h"
#include "app_hv.h"
#include "app_input.h"
#include "app_light.h"
#include "app_settings.h"
#include "app_sound.h"
#include "app_ui.h"
#include "bsp_buzzer.h"
#include "bsp_hv.h"
#include "bsp_i2c.h"
#include "bsp_ldr.h"
#include "bsp_time.h"
#include "bsp_uart.h"
#include "bsp_ws2812.h"
#include "wsh_shell.h"

static uint32_t previous_samples;
static uint32_t previous_ms;
static uint8_t section;
static bool have_samples;

/**
 * \brief           Format a switch in the console's status vocabulary
 * \param[in]       enabled: Current switch value
 * \return          Lowercase state label
 */
static const char* prv_on_off(bool enabled) {
    return enabled ? "on" : "off";
}

/** \brief           Show the RTC source and both applied and requested calibration */
static void prv_print_clock(void) {
    static const char* const weekdays[] = {"n/a", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    const app_clock_status_t status = app_clock_get_status();
    app_clock_datetime_t datetime;

    WSH_SHELL_PRINT_SYS(
        "nexnclxck ONE  |  LIVE 1 Hz  |  Tick %lu ms  |  Ctrl+C to stop\033[K\n",
        (unsigned long)bsp_time_ms()
    );
    if (app_clock_get(&datetime)) {
        const char* weekday =
            (unsigned)datetime.weekday < WSH_SHELL_ARR_LEN(weekdays) ? weekdays[datetime.weekday] : "n/a";

        WSH_SHELL_PRINT(
            "Clock        : %04u-%02u-%02u %s %02u:%02u:%02u | %s\033[K\n",
            (unsigned)datetime.year,
            (unsigned)datetime.month,
            (unsigned)datetime.day,
            weekday,
            (unsigned)datetime.hour,
            (unsigned)datetime.minute,
            (unsigned)datetime.second,
            app_alarm_status()->night ? "night" : "day"
        );
    } else {
        WSH_SHELL_PRINT("Clock        : n/a\033[K\n");
    }
    WSH_SHELL_PRINT(
        "RTC          : %s | LSE %s | Trim %d ppm | Target %d ppm\033[K",
        status.rtc_ready ? "ready" : "not ready",
        status.source_ready ? "ready" : "not ready",
        (int)app_clock_calibration(),
        (int)status.trim_target_ppm
    );
}

/** \brief           Show live timer state and the committed schedule */
static void prv_print_schedule(void) {
    const app_alarm_status_t* alarm = app_alarm_status();
    const app_schedule_t* schedule = app_settings_schedule();
    const app_alarm_settings_t* settings = &schedule->alerts;
    const uint32_t seconds = (alarm->remaining_ms + 999U) / 1000U;
    const uint16_t* values = schedule->options;
    const char* timer = "idle";

    if (alarm->timer == APP_TIMER_RUNNING) {
        timer = "running";
    } else if (alarm->timer == APP_TIMER_PAUSED) {
        timer = "paused";
    }
    WSH_SHELL_PRINT(
        "Alarm        : %02u:%02u %s | Chime %s | Timer %s %02lu:%02lu | Alert %s\033[K\n",
        (unsigned)(settings->hhmm / 100U),
        (unsigned)(settings->hhmm % 100U),
        prv_on_off(settings->enabled),
        prv_on_off(settings->chime),
        timer,
        (unsigned long)(seconds / 60U),
        (unsigned long)(seconds % 60U),
        prv_on_off(alarm->ringing)
    );
    WSH_SHELL_PRINT(
        "Night        : %s %02u:%02u-%02u:%02u | Tubes %u.%u %% | LEDs %u/255 | Cycle %s\033[K\n",
        prv_on_off(values[UI_NIGHT_ENABLED] != 0U),
        (unsigned)(values[UI_NIGHT_START] / 100U),
        (unsigned)(values[UI_NIGHT_START] % 100U),
        (unsigned)(values[UI_NIGHT_END] / 100U),
        (unsigned)(values[UI_NIGHT_END] % 100U),
        (unsigned)(values[UI_NIGHT_DISPLAY] / 10U),
        (unsigned)(values[UI_NIGHT_DISPLAY] % 10U),
        (unsigned)values[UI_NIGHT_LIGHT],
        prv_on_off(values[UI_NIGHT_AUTO] != 0U)
    );
    WSH_SHELL_PRINT(
        "Screens (s)  : Time %u | Date %u | Temp %u | RH %u | Pressure %u\033[K",
        (unsigned)values[SCREEN_TIME],
        (unsigned)values[SCREEN_DATE],
        (unsigned)values[SCREEN_TEMPERATURE],
        (unsigned)values[SCREEN_HUMIDITY],
        (unsigned)values[SCREEN_PRESSURE]
    );
}

/** \brief           Read the completed BME280 request and the latest independent ADC window */
static void prv_print_sensors(void) {
    app_bme280_readings_t readings;
    bsp_ldr_reading_t light;

    if (app_bme280_get(&readings)) {
        const int32_t temperature = readings.temperature_centi_c;
        const uint32_t magnitude = temperature < 0 ? 0U - (uint32_t)temperature : (uint32_t)temperature;
        const uint32_t humidity = readings.humidity_centi_percent;
        /* Round Pa * 100 to integer mmHg, matching the display. */
        const uint32_t pressure = (readings.pressure_centi_pa * 10U + 66661U) / 133322U;

        WSH_SHELL_PRINT(
            "BME280       : %s%lu.%02lu C | RH %lu.%02lu %% | %lu mmHg\033[K\n",
            temperature < 0 ? "-" : "",
            (unsigned long)(magnitude / 100U),
            (unsigned long)(magnitude % 100U),
            (unsigned long)(humidity / 100U),
            (unsigned long)(humidity % 100U),
            (unsigned long)pressure
        );
    } else {
        WSH_SHELL_PRINT("BME280       : n/a\033[K\n");
    }
    if (bsp_ldr_get(&light)) {
        WSH_SHELL_PRINT(
            "GL5528       : %u.%u %% | ADC %u | Avg %u | PA1 %u mV\033[K",
            (unsigned)(light.light_permille / 10U),
            (unsigned)(light.light_permille % 10U),
            (unsigned)light.raw,
            (unsigned)light.mean,
            (unsigned)light.voltage_mv
        );
    } else {
        WSH_SHELL_PRINT("GL5528       : n/a\033[K");
    }
}

/** \brief           Read scan parameters and the accepted frame's global brightness */
static void prv_print_display(void) {
    const app_display_layout_t* layout = app_display_profile()->layout;
    app_display_status_t display;

    if (!app_display_get_status(&display)) {
        WSH_SHELL_PRINT(
            "Tubes        : n/a\033[K\nScan         : %s\033[K",
            nixie_status_name(app_display_last_issue().status)
        );
        return;
    }
    WSH_SHELL_PRINT(
        "Tubes        : Set %u.%u %% | Effective %u.%u %% | %s | %s\033[K\n"
        "Scan         : %u tubes | %u Hz | Blanking %u us | Separators %s\033[K",
        (unsigned)(display.brightness_pm / 10U),
        (unsigned)(display.brightness_pm % 10U),
        (unsigned)(display.effective_brightness_pm / 10U),
        (unsigned)(display.effective_brightness_pm % 10U),
        app_settings_schedule()->options[UI_AMBIENT_DISPLAY] != 0U ? "auto" : "manual",
        display.running ? "running" : "stopped",
        layout != NULL ? (unsigned)layout->digit_count : 0U,
        (unsigned)display.refresh_rate_hz,
        (unsigned)display.blanking_time_us,
        prv_on_off(display.separators_on)
    );
}

/** \brief           Use the validated effect indices and the same names as the UI */
static void prv_print_effects(void) {
    const app_display_layout_t* layout = app_display_profile()->layout;
    const app_ui_effect_settings_t* effects = app_settings_effects();

    WSH_SHELL_PRINT(
        "Effects      : Digits %s | Seconds %s%s\033[K\n"
        "Indicators   : Points %s | Dots %s | Exercise %s\033[K",
        app_ui_effect_names[effects->effect],
        app_ui_effect_names[effects->seconds],
        layout != NULL && layout->digit_count == 6U ? "" : " (inactive)",
        app_ui_points_names[effects->points],
        app_ui_dot_names[effects->dots],
        app_ui_exercise_names[effects->exercise]
    );
}

/** \brief           Show the configured LED effect and global level before pixel masks */
static void prv_print_light(void) {
    app_light_status_t light;

    if (!app_light_get_status(&light)) {
        WSH_SHELL_PRINT("WS2812       : n/a\033[K\nColors       : n/a\033[K");
        return;
    }
    WSH_SHELL_PRINT(
        "WS2812       : Set %u/255 | Effective %u/255 | %s | %u LEDs\033[K\n"
        "Colors       : 0x%02X%02X%02X / 0x%02X%02X%02X | %s | Speed %u/255\033[K",
        (unsigned)light.brightness,
        (unsigned)light.effective_brightness,
        app_settings_schedule()->options[UI_AMBIENT_LIGHT] != 0U ? "auto" : "manual",
        (unsigned)light.led_count,
        (unsigned)light.primary.r,
        (unsigned)light.primary.g,
        (unsigned)light.primary.b,
        (unsigned)light.secondary.r,
        (unsigned)light.secondary.g,
        (unsigned)light.secondary.b,
        ledfx_effect_names[light.effect],
        (unsigned)light.speed
    );
}

/**
 * \brief           Decode the HV state for the dashboard
 * \param[in]       state: Snapshot value
 * \return          Short diagnostic label
 */
static const char* prv_state_name(app_hv_state_t state) {
    switch (state) {
        case APP_HV_OFF:
            return "off";
        case APP_HV_STARTING:
            return "starting";
        case APP_HV_RUNNING:
            return "running";
        case APP_HV_FAULT:
            return "fault";
        default:
            return "n/a";
    }
}

/**
 * \brief           Decode the regulator fault for the dashboard
 * \param[in]       fault: Snapshot value
 * \return          Short diagnostic label
 */
static const char* prv_fault_name(app_hv_fault_t fault) {
    switch (fault) {
        case APP_HV_FAULT_NONE:
            return "none";
        case APP_HV_FAULT_INIT:
            return "init";
        case APP_HV_FAULT_BSP:
            return "bsp";
        case APP_HV_FAULT_NO_REGULATION:
            return "no regulation";
        default:
            return "n/a";
    }
}

/**
 * \brief           Decode the hardware fault for the dashboard
 * \param[in]       fault: Snapshot value
 * \return          Short diagnostic label
 */
static const char* prv_bsp_fault_name(uint8_t fault) {
    switch ((bsp_hv_fault_t)fault) {
        case BSP_HV_FAULT_NONE:
            return "none";
        case BSP_HV_FAULT_INIT:
            return "init";
        case BSP_HV_FAULT_ADC_OVERRUN:
            return "adc overrun";
        case BSP_HV_FAULT_OVERVOLTAGE:
            return "overvoltage";
        case BSP_HV_FAULT_TIMEOUT:
            return "timeout";
        case BSP_HV_FAULT_SHUTDOWN:
            return "shutdown";
        default:
            return "n/a";
    }
}

/** \brief           Derive the ADC rate between successful snapshots, including acquisition delays */
static void prv_print_hv(void) {
    app_hv_status_t status;
    const uint32_t now = bsp_time_ms();
    const uint32_t elapsed_ms = now - previous_ms;
    uint32_t samples;
    char rate[16] = "n/a";

    if (!app_hv_get_status(&status)) {
        have_samples = false;
        WSH_SHELL_PRINT(
            "HV           : n/a\033[K\nPWM          : n/a\033[K\n"
            "Feedback     : n/a\033[K\nFaults       : n/a\033[K"
        );
        return;
    }
    samples = status.samples - previous_samples;
    if (have_samples && elapsed_ms != 0U && samples <= UINT32_MAX / 1000U) {
        WSH_SHELL_SNPRINTF(rate, sizeof(rate), "%lu Hz", (unsigned long)(samples * 1000U / elapsed_ms));
    }
    previous_samples = status.samples;
    previous_ms = now;
    have_samples = true;

    WSH_SHELL_PRINT(
        "HV           : %s | Target %u V | Request/retry %s\033[K\n"
        "PWM          : %lu Hz | Ready %s | Duty %u.%u %% | Limit %u.%u %%\033[K\n",
        prv_state_name(status.state),
        (unsigned)status.target_v,
        prv_on_off(status.requested_enabled),
        (unsigned long)status.pwm_frequency_hz,
        status.pwm_available ? "yes" : "no",
        (unsigned)(status.duty_permille / 10U),
        (unsigned)(status.duty_permille % 10U),
        (unsigned)(status.duty_limit_permille / 10U),
        (unsigned)(status.duty_limit_permille % 10U)
    );
    WSH_SHELL_PRINT(
        "Feedback     : %lu.%03lu V | Filtered %lu.%03lu V | ADC %u | %s\033[K\n"
        "Faults       : HV %s | BSP %s\033[K",
        (unsigned long)(status.voltage_mv / 1000U),
        (unsigned long)(status.voltage_mv % 1000U),
        (unsigned long)(status.filtered_mv / 1000U),
        (unsigned long)(status.filtered_mv % 1000U),
        (unsigned)status.adc_raw,
        rate,
        prv_fault_name(status.fault),
        prv_bsp_fault_name(status.bsp_fault)
    );
}

/** \brief           Compare the saved tone preferences with the current buzzer output */
static void prv_print_sound(void) {
    app_sound_settings_t sound;
    bsp_buzzer_status_t buzzer;

    if (app_sound_get_settings(&sound)) {
        WSH_SHELL_PRINT("Sound        : %s %u %%", prv_on_off(sound.enabled), (unsigned)sound.volume_percent);
    } else {
        WSH_SHELL_PRINT("Sound        : n/a");
    }
    if (bsp_buzzer_get_status(&buzzer)) {
        WSH_SHELL_PRINT(
            " | Buzzer %s | %lu Hz | Volume %u %%\033[K",
            prv_on_off(buzzer.enabled),
            (unsigned long)buzzer.frequency_hz,
            (unsigned)buzzer.volume_percent
        );
    } else {
        WSH_SHELL_PRINT(" | Buzzer n/a\033[K");
    }
}

/**
 * \brief           Label a key using debounced state and the actual long-press event
 * \param[in]       key: Entry from the same foreground snapshot
 * \return          Current logical state
 */
static const char* prv_key_state(const app_input_key_status_t* key) {
    if (key->held) {
        return "held";
    }
    return key->pressed ? "down" : "up";
}

/** \brief           Show logical keys, press counters and physical levels in UI order */
static void prv_print_keys(void) {
    app_input_key_status_t keys[APP_UI_KEY_COUNT];

    app_input_get_status(keys);
    WSH_SHELL_PRINT(
        "Keys         : LEFT %s | RIGHT %s | OK %s | FN %s | Raw %u%u%u%u\033[K\n"
        "Presses      : L %lu | R %lu | OK %lu | FN %lu\033[K",
        prv_key_state(&keys[APP_UI_KEY_LEFT]),
        prv_key_state(&keys[APP_UI_KEY_RIGHT]),
        prv_key_state(&keys[APP_UI_KEY_OK]),
        prv_key_state(&keys[APP_UI_KEY_FN]),
        (unsigned)keys[APP_UI_KEY_LEFT].raw,
        (unsigned)keys[APP_UI_KEY_RIGHT].raw,
        (unsigned)keys[APP_UI_KEY_OK].raw,
        (unsigned)keys[APP_UI_KEY_FN].raw,
        (unsigned long)keys[APP_UI_KEY_LEFT].presses,
        (unsigned long)keys[APP_UI_KEY_RIGHT].presses,
        (unsigned long)keys[APP_UI_KEY_OK].presses,
        (unsigned long)keys[APP_UI_KEY_FN].presses
    );
}

/** \brief           Report transport diagnostics without consuming input */
static void prv_print_io(void) {
    const bsp_uart_rx_stats_t stats = bsp_uart_rx_stats();
    ui2c_t* bus = bsp_i2c_bus();
    const char* state = "n/a";

    if (ui2c_capabilities(bus) != 0U) {
        state = ui2c_busy(bus) ? "busy" : "idle";
    }
    WSH_SHELL_PRINT(
        "I/O          : I2C %s | LED errors %lu\033[K\n"
        "UART RX      : Overflows %lu | UART %lu | DMA %lu\033[K",
        state,
        (unsigned long)bsp_ws2812_error_count(),
        (unsigned long)stats.overflows,
        (unsigned long)stats.uart_errors,
        (unsigned long)stats.dma_errors
    );
}

/**
 * \brief           Send one section per foreground turn to bound blocking UART output
 * \param[in]       elapsed_ms: Unused, ADC timing is measured at the HV snapshot
 * \return          Continue the same frame or wait for the next sample
 */
static app_cli_watch_result_t prv_watch_update(uint32_t elapsed_ms) {
    static const struct {
        uint8_t row;         /*!< First terminal row, starting at one. */
        void (*print)(void); /*!< Render this group without a trailing line break. */
    } sections[] = {
        {7U, prv_print_sensors}, /* Consume the completed BME280 request before its cache expires. */
        {1U, prv_print_clock},
        {4U, prv_print_schedule},
        {9U, prv_print_display},
        {11U, prv_print_effects},
        {13U, prv_print_light},
        {15U, prv_print_hv},
        {19U, prv_print_sound},
        {20U, prv_print_keys},
        {22U, prv_print_io},
    };

    (void)elapsed_ms;
    WSH_SHELL_PRINT("\033[%u;1H", (unsigned)sections[section].row);
    sections[section].print();
    if (++section < WSH_SHELL_ARR_LEN(sections)) {
        return APP_CLI_WATCH_MORE;
    }
    section = 0U;
    return APP_CLI_WATCH_PRINTED;
}

/** \brief           Start a fresh dashboard, discarding any interrupted frame and rate baseline */
void app_cli_info_watch(void) {
    static const app_cli_watch_t dashboard = {
        .name = "info",
        .pending = app_bme280_request,
        .update = prv_watch_update,
        .rows = 23U,
    };

    section = 0U;
    have_samples = false;
    app_cli_watch_start(&dashboard);
}
