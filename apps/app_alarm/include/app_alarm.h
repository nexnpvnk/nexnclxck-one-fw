/**
 * \file            app_alarm.h
 * \brief           Foreground countdown, daily alarm and hourly signal
 */

#ifndef APP_ALARM_H
#define APP_ALARM_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    APP_TIMER_IDLE,
    APP_TIMER_RUNNING,
    APP_TIMER_PAUSED,
} app_timer_state_t;

typedef struct {
    app_timer_state_t timer; /*!< Countdown state, independent of the current view. */
    uint32_t remaining_ms;   /*!< Includes the fractional second across pauses. */
    uint32_t started_ms;     /*!< Start of the current alert. */
    uint16_t value;          /*!< Alarm HHMM or 0000 for timer expiry. */
    bool ringing;            /*!< Active even if sound is disabled. */
    bool night;              /*!< Scheduled quiet period, including temporary wake. */
} app_alarm_status_t;

/* Call once after restoring preferences and before each input service pass. */
void app_alarm_process(void);
const app_alarm_status_t* app_alarm_status(void);
void app_alarm_dismiss(void);
bool app_timer_start(uint16_t seconds);
void app_timer_toggle_pause(void);
void app_timer_reset(void);

#endif /* APP_ALARM_H */
