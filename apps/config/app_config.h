/**
 * \file            app_config.h
 * \brief           Factory settings and behavior shared by both clock editions
 */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* A valid Flash record overrides the following preferences at startup.
 * The owning modules supply the effect enums and validate their ranges. */

/* Nixie display. The menu also uses the factory level, so keep it visible (1..1000). */
#define APP_CFG_DISPLAY_BRIGHTNESS_PM     1000U
#define APP_CFG_DISPLAY_EFFECT            APP_UI_EFFECT_CROSSFADE
#define APP_CFG_SECONDS_EFFECT            APP_UI_EFFECT_CROSSFADE
#define APP_CFG_DISPLAY_DOTS              APP_UI_DOTS_PROGRESS
#define APP_CFG_DISPLAY_POINTS            APP_UI_POINTS_RTC
#define APP_CFG_EXERCISE_MODE             APP_UI_EXERCISE_ALL

/* Automatic brightness. Independent switches for tubes and WS2812. */
#define APP_CFG_AMBIENT_DISPLAY_ENABLED   0U
#define APP_CFG_AMBIENT_LIGHT_ENABLED     0U

/* Automatic screens. Zero disables the cycle for time or skips an individual screen. */
#define APP_CFG_AUTO_TIME_S               120U
#define APP_CFG_AUTO_DATE_S               3U
#define APP_CFG_AUTO_TEMPERATURE_S        3U
#define APP_CFG_AUTO_HUMIDITY_S           3U
#define APP_CFG_AUTO_PRESSURE_S           3U

/* Night interval in decimal HHMM. Write 07:00 as 700U to avoid an octal literal. */
#define APP_CFG_NIGHT_ENABLED             0U
#define APP_CFG_NIGHT_START_HHMM          2300U
#define APP_CFG_NIGHT_END_HHMM            700U
#define APP_CFG_NIGHT_DISPLAY_PM          150U
#define APP_CFG_NIGHT_LIGHT_BRIGHTNESS    0U
#define APP_CFG_NIGHT_AUTO_ENABLED        0U

/* Lighting. RGB channels, speed and brightness use 0..255. */
#define APP_CFG_LIGHT_EFFECT              LEDFX_EFFECT_STATIC
#define APP_CFG_LIGHT_PRIMARY             {255U, 80U, 8U}
#define APP_CFG_LIGHT_SECONDARY           {0U, 32U, 255U}
#define APP_CFG_LIGHT_SPEED               128U
#define APP_CFG_LIGHT_BRIGHTNESS          64U

/* Sound preferences and signed clock correction in ppm. */
#define APP_CFG_SOUND_ENABLED             1U
#define APP_CFG_SOUND_VOLUME_PERCENT      5U
#define APP_CFG_RTC_TRIM_PPM              0

/* Daily alarm and hourly signal. The countdown is volatile. */
#define APP_CFG_ALARM_HHMM                700U
#define APP_CFG_ALARM_ENABLED             0U
#define APP_CFG_CHIME_ENABLED             0U

/* Service menu voltage. The panel profile supplies the scan timing defaults. */
#define APP_CFG_HV_TARGET_V               180U

/* Startup and behavior parameters below are never stored in Flash. */
/* GL5528 divider scale. Full white WS2812 can contribute about 150 permille in the dark. */
#define APP_CFG_AMBIENT_DARK_PM           180U
#define APP_CFG_AMBIENT_BRIGHT_PM         900U
#define APP_CFG_AMBIENT_MIN_PM            50U

#define APP_CFG_BME280_SAMPLE_INTERVAL_MS 250U
#define APP_CFG_BME280_PREFETCH_MS        250U
#define APP_CFG_BME280_REQUEST_TIMEOUT_MS 250U
#define APP_CFG_TEMPERATURE_RGB           {255U, 60U, 0U}
#define APP_CFG_HUMIDITY_RGB              {0U, 96U, 255U}
#define APP_CFG_PRESSURE_RGB              {0U, 255U, 96U}
#define APP_CFG_EXERCISE_INTERVAL_MS      300000U
#define APP_CFG_EXERCISE_STEP_MS          250U

/* Shared buzzer pitch, startup and button tones. */
#define APP_CFG_SOUND_FREQUENCY_HZ        2800U
#define APP_CFG_SOUND_DURATION_MS         35U
#define APP_CFG_SOUND_LONG_MS             (4U * APP_CFG_SOUND_DURATION_MS)
#define APP_CFG_SOUND_CANCEL_HZ           2200U
#define APP_CFG_SOUND_CANCEL_MS           90U
#define APP_CFG_SOUND_STARTUP_MS          100U
#define APP_CFG_SOUND_RESET_MS            500U

#define APP_CFG_ALERT_DARK_PM             50U
#define APP_CFG_ALERT_DURATION_MS         60000U
/* A burst uses equal tone and gap lengths. */
#define APP_CFG_CHIME_TONE_MS             75U
#define APP_CFG_ALARM_TONE_MS             65U
#define APP_CFG_TIMER_TONE_MS             100U

/* Input, manual viewing and menu timeouts. */
#define APP_CFG_RESET_HOLD_MS             10000U
#define APP_CFG_LONG_PRESS_MS             1000U
#define APP_CFG_MANUAL_SCREEN_MS          10000U
#define APP_CFG_NIGHT_WAKE_MS             30000U
#define APP_CFG_MENU_TIMEOUT_MS           30000U
#define APP_CFG_QUICK_STEP_PERCENT        5U
#define APP_CFG_EFFECT_PREVIEW_DELAY_MS   650U
#define APP_CFG_MENU_ERROR_MS             800U
#define APP_CFG_MENU_FADE_MS              900U

/* Arrow key repeat and acceleration while editing a value. */
#define APP_CFG_REPEAT_DELAY_MS           400U
#define APP_CFG_REPEAT_MEDIUM_AFTER_MS    1200U
#define APP_CFG_REPEAT_FAST_AFTER_MS      2500U
#define APP_CFG_REPEAT_SLOW_MS            150U
#define APP_CFG_REPEAT_MEDIUM_MS          60U
#define APP_CFG_REPEAT_FAST_MS            20U

#endif /* APP_CONFIG_H */
