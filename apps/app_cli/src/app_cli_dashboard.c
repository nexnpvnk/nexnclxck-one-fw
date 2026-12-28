/**
 * \file            app_cli_dashboard.c
 * \brief           Read-only clock dashboard for the info monitor
 */

/* SPDX-License-Identifier: Apache-2.0 */

#include "app_cli_info.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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

#define DASH_INTERVAL_MS 100U
#define DASH_WIDTH       39U
#define DASH_LEFT        1U
#define DASH_RIGHT       (DASH_LEFT + DASH_WIDTH + 1U)

#define DASH_CLOCK       "\033[0;30;46m"
#define DASH_SENSOR      "\033[0;30;42m"
#define DASH_OUTPUT      "\033[0;30;45m"
#define DASH_POWER       "\033[0;30;43m"
#define DASH_IO          "\033[1;37;44m"
#define DASH_FAULT       "\033[1;37;41m"

static uint32_t previous_samples;
static uint32_t previous_ms;
static uint8_t section;
static bool have_samples;
static bool environment_visible;

/**
 * \brief           Format a switch in the console's status vocabulary
 * \param[in]       enabled: Current switch value
 * \return          Lowercase state label
 */
static const char* prv_on_off(bool enabled) {
    return enabled ? "on" : "off";
}

/**
 * \brief           Replace exactly one half-row, keeping styles outside the width budget
 * \param[in]       row: One-based terminal row
 * \param[in]       column: First column of the block
 * \param[in]       style: ANSI style or an empty string
 * \param[in]       format: Optional tab separates the left label from the right-aligned field
 * \param[in]       ...: Values for the format string
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 4, 5)))
#endif /* defined(__GNUC__) || defined(__clang__) */
static void prv_cell(uint8_t row, uint8_t column, const char* style, const char* format, ...) {
    char text[DASH_WIDTH - 1U]; /* One space on either side of the content. */
    char* separator;
    const char* right = "";
    va_list args;

    va_start(args, format);
    if (vsnprintf(text, sizeof(text), format, args) < 0) {
        text[0] = '\0';
    }
    va_end(args);

    /* Expand the gap locally. Never send a terminal-dependent tab stop. */
    separator = strchr(text, '\t');
    if (separator != NULL) {
        *separator = '\0';
        right = separator + 1;
    }
    WSH_SHELL_PRINT(
        "\033[%u;%uH%s %s%*s " WSH_SHELL_ESC_RESET_STYLE,
        (unsigned)row,
        (unsigned)column,
        style,
        text,
        (int)(DASH_WIDTH - 2U - strlen(text)),
        right
    );
}

/**
 * \brief           Select a ten-character window for a %.10s gauge without a scratch buffer
 * \param[in]       value: Measured level
 * \param[in]       maximum: Full scale (1000 permille or 255 LED steps)
 * \return          Filled cells followed by the remaining track
 */
static const char* prv_bar(uint16_t value, uint16_t maximum) {
    const unsigned filled = value >= maximum ? 10U : (value * 10U + maximum / 2U) / maximum;

    return &"##########----------"[10U - filled];
}

/**
 * \brief           Show a permille reading next to its gauge
 * \param[in]       row: Terminal row
 * \param[in]       column: First column of the block
 * \param[in]       style: ANSI style or an empty string
 * \param[in]       label: Level name
 * \param[in]       value: Level in permille
 */
static void prv_percent(uint8_t row, uint8_t column, const char* style, const char* label, uint16_t value) {
    prv_cell(
        row,
        column,
        style,
        "%-9s [%.10s]\t%3u.%u %%",
        label,
        prv_bar(value, 1000U),
        (unsigned)(value / 10U),
        (unsigned)(value % 10U)
    );
}

/** \brief           Show identity, calendar and both applied and requested trim */
static void prv_print_clock(void) {
    static const char* const weekdays[] = {"n/a", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    const app_clock_status_t status = app_clock_get_status();
    app_clock_datetime_t datetime;

    WSH_SHELL_PRINT(
        "\033[1;1H\033[1;37;44m  nexnclxck ONE     LIVE  %3u ms      Tick %10lu ms      Ctrl+C  stop     " WSH_SHELL_ESC_RESET_STYLE,
        (unsigned)DASH_INTERVAL_MS,
        (unsigned long)bsp_time_ms()
    );
    prv_cell(2U, DASH_LEFT, DASH_CLOCK, "CLOCK\t%s", app_alarm_status()->night ? "night" : "day");
    if (app_clock_get(&datetime)) {
        const char* weekday =
            (unsigned)datetime.weekday < WSH_SHELL_ARR_LEN(weekdays) ? weekdays[datetime.weekday] : "n/a";

        prv_cell(
            3U,
            DASH_LEFT,
            WSH_SHELL_ECS_SET_MODE_BOLD,
            "%04u-%02u-%02u  %s\t%02u:%02u:%02u",
            (unsigned)datetime.year,
            (unsigned)datetime.month,
            (unsigned)datetime.day,
            weekday,
            (unsigned)datetime.hour,
            (unsigned)datetime.minute,
            (unsigned)datetime.second
        );
    } else {
        prv_cell(3U, DASH_LEFT, WSH_SHELL_COLOR_WARN, "Calendar unavailable");
    }
    prv_cell(
        4U,
        DASH_LEFT,
        status.rtc_ready && status.source_ready ? "" : WSH_SHELL_COLOR_WARN,
        "RTC %s\tLSE %9s",
        status.rtc_ready ? "ready" : "not ready",
        status.source_ready ? "ready" : "not ready"
    );
    prv_cell(
        5U,
        DASH_LEFT,
        "",
        "Trim %4d ppm\tTarget %4d ppm",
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
    prv_cell(
        6U,
        DASH_LEFT,
        "",
        "Alarm %02u:%02u %s\tChime %3s",
        (unsigned)(settings->hhmm / 100U),
        (unsigned)(settings->hhmm % 100U),
        prv_on_off(settings->enabled),
        prv_on_off(settings->chime)
    );
    prv_cell(
        7U,
        DASH_LEFT,
        alarm->ringing ? DASH_POWER : "",
        "Timer %02lu:%02lu %s\tAlert %3s",
        (unsigned long)(seconds / 60U),
        (unsigned long)(seconds % 60U),
        timer,
        prv_on_off(alarm->ringing)
    );
    prv_cell(8U, DASH_LEFT, DASH_CLOCK, "NIGHT + SCREEN CYCLE\t%s", prv_on_off(values[UI_NIGHT_ENABLED] != 0U));
    prv_cell(
        9U,
        DASH_LEFT,
        "",
        "%02u:%02u - %02u:%02u\tAuto cycle %3s",
        (unsigned)(values[UI_NIGHT_START] / 100U),
        (unsigned)(values[UI_NIGHT_START] % 100U),
        (unsigned)(values[UI_NIGHT_END] / 100U),
        (unsigned)(values[UI_NIGHT_END] % 100U),
        prv_on_off(values[UI_NIGHT_AUTO] != 0U)
    );
    prv_cell(
        10U,
        DASH_LEFT,
        "",
        "Tubes %3u.%u %%\tLEDs %3u/255",
        (unsigned)(values[UI_NIGHT_DISPLAY] / 10U),
        (unsigned)(values[UI_NIGHT_DISPLAY] % 10U),
        (unsigned)values[UI_NIGHT_LIGHT]
    );
    prv_cell(
        11U,
        DASH_LEFT,
        "",
        "Time %3u s\tDate %3u s",
        (unsigned)values[SCREEN_TIME],
        (unsigned)values[SCREEN_DATE]
    );
    prv_cell(
        12U,
        DASH_LEFT,
        "",
        "Temp %3u s   RH %3u s\tPress %3u s",
        (unsigned)values[SCREEN_TEMPERATURE],
        (unsigned)values[SCREEN_HUMIDITY],
        (unsigned)values[SCREEN_PRESSURE]
    );
}

/** \brief           Share the UI sensor request without holding up faster dashboard sections */
static void prv_print_sensors(void) {
    app_bme280_readings_t readings;
    bsp_ldr_reading_t light;
    ui2c_t* bus = bsp_i2c_bus();
    const char* state = "n/a";

    if (ui2c_capabilities(bus) != 0U) {
        state = ui2c_busy(bus) ? "busy" : "idle";
    }
    prv_cell(13U, DASH_LEFT, DASH_SENSOR, "BME280\tI2C %4s", state);
    if (!app_bme280_request()) {
        environment_visible = app_bme280_get(&readings);
        if (environment_visible) {
            const int32_t temperature = readings.temperature_centi_c;
            const uint32_t magnitude = temperature < 0 ? 0U - (uint32_t)temperature : (uint32_t)temperature;
            const uint32_t humidity = readings.humidity_centi_percent;
            const uint32_t pressure = (readings.pressure_centi_pa * 10U + 66661U) / 133322U;
            char degrees[14];

            WSH_SHELL_SNPRINTF(
                degrees,
                sizeof(degrees),
                "%s%lu.%02lu",
                temperature < 0 ? "-" : "",
                (unsigned long)(magnitude / 100U),
                (unsigned long)(magnitude % 100U)
            );
            prv_cell(
                14U,
                DASH_LEFT,
                "",
                "Temp %6s C\tRH %3lu.%02lu %%",
                degrees,
                (unsigned long)(humidity / 100U),
                (unsigned long)(humidity % 100U)
            );
            prv_cell(15U, DASH_LEFT, "", "Pressure\t%4lu mmHg", (unsigned long)pressure);
        }
    }
    if (!environment_visible) {
        prv_cell(14U, DASH_LEFT, "", "Temp n/a\tRH n/a");
        prv_cell(15U, DASH_LEFT, "", "Pressure\tn/a");
    }
    prv_cell(16U, DASH_LEFT, DASH_SENSOR, "GL5528\tPA1");
    if (bsp_ldr_get(&light)) {
        prv_percent(17U, DASH_LEFT, WSH_SHELL_ECS_SET_MODE_BOLD, "Ambient", light.light_permille);
        prv_cell(
            18U,
            DASH_LEFT,
            "",
            "ADC %4u    Avg %4u\t%4u mV",
            (unsigned)light.raw,
            (unsigned)light.mean,
            (unsigned)light.voltage_mv
        );
    } else {
        prv_cell(17U, DASH_LEFT, "", "Ambient\tn/a");
        prv_cell(18U, DASH_LEFT, "", "ADC  n/a    Avg  n/a\tn/a");
    }
}

/** \brief           Read scan parameters and the confirmed transitions for the active panel */
static void prv_print_display(void) {
    const app_display_layout_t* layout = app_display_profile()->layout;
    const app_ui_effect_settings_t* effects = app_settings_effects();
    app_display_status_t display;
    const char* mode = app_settings_schedule()->options[UI_AMBIENT_DISPLAY] != 0U ? "auto" : "manual";
    const uint8_t tubes = layout != NULL ? layout->digit_count : 0U;
    const bool ready = app_display_get_status(&display);

    if (ready) {
        prv_cell(
            2U,
            DASH_RIGHT,
            DASH_OUTPUT,
            "DISPLAY\t%u tubes  %-6s  %7s",
            (unsigned)tubes,
            mode,
            display.running ? "running" : "stopped"
        );
        prv_percent(3U, DASH_RIGHT, "", "Set", display.brightness_pm);
        prv_percent(4U, DASH_RIGHT, WSH_SHELL_ECS_SET_MODE_BOLD, "Effective", display.effective_brightness_pm);
        prv_cell(
            5U,
            DASH_RIGHT,
            "",
            "Scan %3u Hz\tBlanking %5u us",
            (unsigned)display.refresh_rate_hz,
            (unsigned)display.blanking_time_us
        );
    } else {
        prv_cell(2U, DASH_RIGHT, DASH_FAULT, "DISPLAY\tunavailable");
        prv_cell(3U, DASH_RIGHT, "", "%s", nixie_status_name(app_display_last_issue().status));
        prv_cell(4U, DASH_RIGHT, "", "Effective\tn/a");
        prv_cell(5U, DASH_RIGHT, "", "Scan n/a\tBlanking n/a");
    }
    prv_cell(
        6U,
        DASH_RIGHT,
        "",
        "Digits %s\t%s %10s",
        app_ui_effect_names[effects->effect],
        tubes == 6U ? "Seconds" : "SS(off)",
        app_ui_effect_names[effects->seconds]
    );
    prv_cell(
        7U,
        DASH_RIGHT,
        "",
        "Points %s\tDots %8s",
        app_ui_points_names[effects->points],
        app_ui_dot_names[effects->dots]
    );
    prv_cell(
        8U,
        DASH_RIGHT,
        "",
        "Exercise %s\tSeparators %3s",
        app_ui_exercise_names[effects->exercise],
        ready ? prv_on_off(display.separators_on) : "n/a"
    );
}

/**
 * \brief           Highlight accumulated driver errors until reset
 * \param[in]       row: Terminal row in the right column
 * \param[in]       label: Counter name
 * \param[in]       count: Errors since boot
 */
static void prv_counter(uint8_t row, const char* label, uint32_t count) {
    prv_cell(row, DASH_RIGHT, count > 0U ? DASH_FAULT : "", "%s\t%lu", label, (unsigned long)count);
}

/** \brief           Show the backlight settings and the driver's cumulative failure count */
static void prv_print_light(void) {
    app_light_status_t light;
    const char* mode = app_settings_schedule()->options[UI_AMBIENT_LIGHT] != 0U ? "auto" : "manual";

    if (app_light_get_status(&light)) {
        prv_cell(9U, DASH_RIGHT, DASH_OUTPUT, "LIGHT / WS2812\t%2u LEDs  %6s", (unsigned)light.led_count, mode);
        prv_cell(
            10U,
            DASH_RIGHT,
            "",
            "%-9s [%.10s]\t%3u/255",
            "Set",
            prv_bar(light.brightness, 255U),
            (unsigned)light.brightness
        );
        prv_cell(
            11U,
            DASH_RIGHT,
            WSH_SHELL_ECS_SET_MODE_BOLD,
            "%-9s [%.10s]\t%3u/255",
            "Effective",
            prv_bar(light.effective_brightness, 255U),
            (unsigned)light.effective_brightness
        );
        prv_cell(
            12U,
            DASH_RIGHT,
            "",
            "Effect %s\tSpeed %3u/255",
            ledfx_effect_names[light.effect],
            (unsigned)light.speed
        );
        prv_cell(
            13U,
            DASH_RIGHT,
            "",
            "Main #%02X%02X%02X\tAlt #%02X%02X%02X",
            (unsigned)light.primary.r,
            (unsigned)light.primary.g,
            (unsigned)light.primary.b,
            (unsigned)light.secondary.r,
            (unsigned)light.secondary.g,
            (unsigned)light.secondary.b
        );
    } else {
        prv_cell(9U, DASH_RIGHT, DASH_FAULT, "LIGHT / WS2812\tunavailable");
        prv_cell(10U, DASH_RIGHT, "", "Set\tn/a");
        prv_cell(11U, DASH_RIGHT, "", "Effective\tn/a");
        prv_cell(12U, DASH_RIGHT, "", "Effect n/a\tSpeed n/a");
        prv_cell(13U, DASH_RIGHT, "", "Main n/a\tAlt n/a");
    }
    prv_counter(14U, "WS2812 errors", bsp_ws2812_error_count());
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

/** \brief           Calculate ADC rate between snapshots without disturbing the HV controller */
static void prv_print_hv(void) {
    app_hv_status_t status;
    const uint32_t now = bsp_time_ms();
    const uint32_t elapsed_ms = now - previous_ms;
    uint32_t samples;
    bool fault;
    char rate[16] = "n/a";

    if (!app_hv_get_status(&status)) {
        have_samples = false;
        prv_cell(15U, DASH_RIGHT, DASH_FAULT, "HV / DC-DC\tunavailable");
        for (uint8_t row = 16U; row <= 21U; ++row) {
            prv_cell(row, DASH_RIGHT, "", " ");
        }
        return;
    }
    samples = status.samples - previous_samples;
    if (have_samples && elapsed_ms != 0U && samples <= UINT32_MAX / 1000U) {
        WSH_SHELL_SNPRINTF(rate, sizeof(rate), "%lu Hz", (unsigned long)(samples * 1000U / elapsed_ms));
    }
    previous_samples = status.samples;
    previous_ms = now;
    have_samples = true;
    fault = status.state == APP_HV_FAULT || status.fault != APP_HV_FAULT_NONE || status.bsp_fault != BSP_HV_FAULT_NONE;

    prv_cell(15U, DASH_RIGHT, fault ? DASH_FAULT : DASH_POWER, "HV / DC-DC\t%s", prv_state_name(status.state));
    prv_cell(
        16U,
        DASH_RIGHT,
        "",
        "Target %3u V\tRequest/retry %3s",
        (unsigned)status.target_v,
        prv_on_off(status.requested_enabled)
    );
    prv_cell(
        17U,
        DASH_RIGHT,
        "",
        "Out %3lu.%03lu V\tFiltered %3lu.%03lu V",
        (unsigned long)(status.voltage_mv / 1000U),
        (unsigned long)(status.voltage_mv % 1000U),
        (unsigned long)(status.filtered_mv / 1000U),
        (unsigned long)(status.filtered_mv % 1000U)
    );
    prv_cell(
        18U,
        DASH_RIGHT,
        "",
        "Duty %3u.%u%% [%.10s]\tLimit %3u.%u%%",
        (unsigned)(status.duty_permille / 10U),
        (unsigned)(status.duty_permille % 10U),
        prv_bar(status.duty_permille, 1000U),
        (unsigned)(status.duty_limit_permille / 10U),
        (unsigned)(status.duty_limit_permille % 10U)
    );
    prv_cell(
        19U,
        DASH_RIGHT,
        "",
        "PWM %5lu Hz\tReady %3s",
        (unsigned long)status.pwm_frequency_hz,
        status.pwm_available ? "yes" : "no"
    );
    prv_cell(
        20U,
        DASH_RIGHT,
        "",
        "ADC %4u %8s\tSamples %10lu",
        (unsigned)status.adc_raw,
        rate,
        (unsigned long)status.samples
    );
    prv_cell(
        21U,
        DASH_RIGHT,
        fault ? WSH_SHELL_COLOR_RED : "",
        "HV %s\tBSP %12s",
        prv_fault_name(status.fault),
        prv_bsp_fault_name(status.bsp_fault)
    );
}

/** \brief           Compare the saved tone preferences with the current buzzer output */
static void prv_print_sound(void) {
    app_sound_settings_t sound;
    bsp_buzzer_status_t buzzer;

    if (app_sound_get_settings(&sound)) {
        prv_cell(
            19U,
            DASH_LEFT,
            DASH_CLOCK,
            "SOUND / BUZZER  %s\tSet %3u %%",
            prv_on_off(sound.enabled),
            (unsigned)sound.volume_percent
        );
    } else {
        prv_cell(19U, DASH_LEFT, DASH_CLOCK, "SOUND / BUZZER\tn/a");
    }
    if (bsp_buzzer_get_status(&buzzer)) {
        prv_cell(
            20U,
            DASH_LEFT,
            "",
            "Output %-3s  %5lu Hz\tVolume %3u %%",
            prv_on_off(buzzer.enabled),
            (unsigned long)buzzer.frequency_hz,
            (unsigned)buzzer.volume_percent
        );
    } else {
        prv_cell(20U, DASH_LEFT, "", "Output unavailable");
    }
}

/** \brief           Keep each key's raw level, debounced state and count on the same row */
static void prv_print_keys(void) {
    static const char* const names[APP_UI_KEY_COUNT] = {
        [APP_UI_KEY_LEFT] = "LEFT",
        [APP_UI_KEY_RIGHT] = "RIGHT",
        [APP_UI_KEY_OK] = "OK",
        [APP_UI_KEY_FN] = "FN",
    };
    app_input_key_status_t keys[APP_UI_KEY_COUNT];

    app_input_get_status(keys);
    prv_cell(21U, DASH_LEFT, DASH_IO, "KEYS      State    Raw\tPresses");
    for (uint8_t idx = 0U; idx < APP_UI_KEY_COUNT; ++idx) {
        const app_input_key_status_t* key = &keys[idx];
        const char* style = "";
        const char* state = "up";

        if (key->held) {
            style = DASH_POWER;
            state = "held";
        } else if (key->pressed) {
            style = DASH_SENSOR;
            state = "down";
        }
        prv_cell(
            (uint8_t)(22U + idx),
            DASH_LEFT,
            style,
            "%-9s %-9s %u\t%10lu",
            names[idx],
            state,
            (unsigned)key->raw,
            (unsigned long)key->presses
        );
    }
}

/** \brief           Report receive losses without consuming input */
static void prv_print_uart(void) {
    const bsp_uart_rx_stats_t stats = bsp_uart_rx_stats();

    prv_cell(22U, DASH_RIGHT, DASH_IO, "UART RX\tsince boot");
    prv_counter(23U, "Overflows", stats.overflows);
    prv_counter(24U, "UART errors", stats.uart_errors);
    prv_counter(25U, "DMA errors", stats.dma_errors);
}

/**
 * \brief           Send one section per foreground turn to bound blocking UART output
 * \param[in]       elapsed_ms: Unused, ADC timing is measured at the HV snapshot
 * \return          Continue the same frame or wait for the next sample
 */
static app_cli_watch_result_t prv_watch_update(uint32_t elapsed_ms) {
    static void (*const sections[])(void) = {
        prv_print_clock,
        prv_print_schedule,
        prv_print_sensors,
        prv_print_sound,
        prv_print_keys,
        prv_print_display,
        prv_print_light,
        prv_print_hv,
        prv_print_uart,
    };

    (void)elapsed_ms;
    sections[section]();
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
        .interval_ms = DASH_INTERVAL_MS,
        .update = prv_watch_update,
        .rows = 25U,
    };

    section = 0U;
    have_samples = false;
    environment_visible = false;
    app_cli_watch_start(&dashboard);
}
