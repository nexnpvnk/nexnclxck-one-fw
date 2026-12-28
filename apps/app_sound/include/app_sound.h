#ifndef APP_SOUND_H
#define APP_SOUND_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_SOUND_MAX_DURATION_MS 60000U

typedef struct {
    bool enabled;           /*!< Play application-generated tones. */
    uint8_t volume_percent; /*!< Buzzer drive level from 0 to 100. */
} app_sound_settings_t;

bool app_sound_get_settings(app_sound_settings_t* settings);
bool app_sound_set_settings(const app_sound_settings_t* settings);

/* Play a single nonblocking tone.
 * A new call replaces the currently active tone.
 * Returns false if the buzzer is muted, unavailable, manually enabled,
 * or the arguments are invalid. */
bool app_sound_beep(uint32_t frequency_hz, uint32_t duration_ms);

/* Play a nonblocking group of equal tones separated by equally long gaps.
 * The whole group follows the same replacement and volume rules as a single tone. */
bool app_sound_burst(uint32_t frequency_hz, uint32_t tone_ms, uint8_t count);

/* Sample the edited level without changing the committed preference. */
void app_sound_preview_volume(uint8_t volume, uint32_t frequency_hz, uint32_t duration_ms);

/* Cancel the active application tone and any remaining pulses.
 * Does not affect a manually enabled buzzer. */
void app_sound_cancel(void);

/* Call regularly from the foreground main loop. */
void app_sound_process(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_SOUND_H */
