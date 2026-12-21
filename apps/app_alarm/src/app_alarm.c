/**
 * \file            app_alarm.c
 * \brief           Schedule audible and visual events independently of display readiness
 */

#include "app_alarm.h"

#include "app_clock.h"
#include "app_config.h"
#include "app_settings.h"
#include "app_sound.h"
#include "bsp_time.h"

#define CLOCK_POLL_MS 50U

_Static_assert(
    APP_CFG_ALERT_TONE_MS < 1000U && APP_CFG_CHIME_TONE_MS <= APP_SOUND_MAX_DURATION_MS,
    "Signals must fit the buzzer and leave a gap between pulses"
);

static app_alarm_status_t status;
static uint32_t updated_ms;
static uint32_t pulse_ms;

/**
 * \brief           Read the current foreground state
 * \return          Live status, updated by the foreground service and user actions
 */
const app_alarm_status_t* app_alarm_status(void) {
    return &status;
}

/** \brief           Stop an alert without cancelling a separate running timer */
void app_alarm_dismiss(void) {
    if (status.ringing) {
        status.ringing = false;
        app_sound_cancel();
    }
}

/**
 * \brief           Start a countdown from a valid MMSS duration
 * \param[in]       seconds: Duration in seconds, up to 99 minutes and 59 seconds
 * \return          True when a new countdown was started
 */
bool app_timer_start(uint16_t seconds) {
    if (seconds == 0U || seconds > 99U * 60U + 59U || status.timer != APP_TIMER_IDLE) {
        return false;
    }
    status.remaining_ms = (uint32_t)seconds * 1000U;
    updated_ms = bsp_time_ms();
    status.timer = APP_TIMER_RUNNING;
    return true;
}

/** \brief           Discard the countdown, including its fractional second */
void app_timer_reset(void) {
    status.timer = APP_TIMER_IDLE;
    status.remaining_ms = 0U;
}

/**
 * \brief           Restart the alert duration and allow an immediate tone
 * \param[in]       now: Monotonic time in milliseconds
 * \param[in]       value: Alarm HHMM or zero for an expired countdown
 */
static void prv_ring(uint32_t now, uint16_t value) {
    status.ringing = true;
    status.started_ms = now;
    pulse_ms = now - 1000U;
    status.value = value;
}

/**
 * \brief           Account for elapsed time before processing timer controls
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_update_timer(uint32_t now) {
    uint32_t elapsed = now - updated_ms;

    if (status.timer != APP_TIMER_RUNNING) {
        return;
    }
    updated_ms = now;
    if (elapsed < status.remaining_ms) {
        status.remaining_ms -= elapsed;
    } else {
        app_timer_reset();
        prv_ring(now, 0U);
    }
}

/** \brief           Pause or resume without reviving an expired timer */
void app_timer_toggle_pause(void) {
    uint32_t now = bsp_time_ms();

    prv_update_timer(now);
    if (status.timer == APP_TIMER_RUNNING) {
        status.timer = APP_TIMER_PAUSED;
    } else if (status.timer == APP_TIMER_PAUSED) {
        updated_ms = now;
        status.timer = APP_TIMER_RUNNING;
    }
}

/**
 * \brief           Observe calendar minute changes independently of the visible screen
 * \param[in]       time: Valid local date and time
 * \param[in]       now: Monotonic timestamp in milliseconds
 */
static void prv_minute_events(const app_clock_datetime_t* time, uint32_t now) {
    static uint16_t previous = UINT16_MAX;
    static uint32_t last_alarm;
    static uint32_t last_chime;
    const app_alarm_settings_t* alerts = &app_settings_schedule()->alerts;
    uint16_t hhmm = time->hour * 100U + time->minute;
    uint16_t before = previous;
    uint32_t date;
    uint32_t stamp;

    if (hhmm == previous) {
        return;
    }
    previous = hhmm;
    if (before == UINT16_MAX) {
        return; /* No replay on boot in the middle of a minute. */
    }
    date = ((uint32_t)time->year * 13U + time->month) * 32U + time->day;
    stamp = (date << 12U) | hhmm;
    if (alerts->enabled && hhmm == alerts->hhmm && last_alarm != stamp) {
        last_alarm = stamp;
        prv_ring(now, hhmm);
    }
    if (time->minute == 0U &&
        time->second == 0U &&
        before % 100U == 59U &&
        (before / 100U + 1U) % 24U == time->hour &&
        last_chime != stamp) {
        last_chime = stamp;
        if (alerts->chime && !status.night && !status.ringing) {
            (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_CHIME_TONE_MS);
        }
    }
}

/**
 * \brief           Keep the last quiet state across transient clock read failures
 * \param[in]       now: Monotonic time in milliseconds
 */
static void prv_poll_clock(uint32_t now) {
    const uint16_t* options = app_settings_schedule()->options;
    uint16_t start = options[UI_NIGHT_START];
    uint16_t end = options[UI_NIGHT_END];
    app_clock_status_t clock = app_clock_get_status();
    app_clock_datetime_t time;
    uint16_t hhmm;
    bool night;

    if (!clock.rtc_ready ||
        !clock.source_ready ||
        !app_clock_get(&time) ||
        time.hour > 23U ||
        time.minute > 59U ||
        time.second > 59U) {
        return;
    }
    hhmm = time.hour * 100U + time.minute;
    night =
        options[UI_NIGHT_ENABLED] != 0U && (start <= end ? hhmm >= start && hhmm < end : hhmm >= start || hhmm < end);
    if (night && !status.night) {
        app_sound_cancel();
    }
    status.night = night;
    if (app_clock_datetime_is_valid(&time)) {
        prv_minute_events(&time, now);
    }
}

/** \brief           Advance the independent countdown and schedule quiet-aware sound pulses */
void app_alarm_process(void) {
    static uint32_t last_poll_ms = 0U - CLOCK_POLL_MS;
    uint32_t now = bsp_time_ms();

    prv_update_timer(now);
    if (now - last_poll_ms >= CLOCK_POLL_MS || (status.ringing && now - pulse_ms >= 1000U)) {
        last_poll_ms = now;
        prv_poll_clock(now);
    }
    if (!status.ringing) {
        return;
    }
    if (now - status.started_ms >= APP_CFG_ALERT_DURATION_MS) {
        app_alarm_dismiss();
    } else if (now - pulse_ms >= 1000U) {
        pulse_ms = now;
        if (!status.night) {
            (void)app_sound_beep(APP_CFG_SOUND_FREQUENCY_HZ, APP_CFG_ALERT_TONE_MS);
        }
    }
}
