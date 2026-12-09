#include "app_sound.h"

#include "bsp_buzzer.h"
#include "bsp_time.h"

#include <stddef.h>

static struct {
    bool active;
    bool muted;
    uint32_t started_ms;
    uint32_t duration_ms;
    uint32_t previous_frequency_hz;
} sound;

/**
 * \brief           Read the application mute preference and the shared buzzer volume
 * \param[out]      settings: Current settings on success
 * \return          Whether the settings could be read
 */
bool app_sound_get_settings(app_sound_settings_t* settings) {
    bsp_buzzer_status_t status;

    if (settings == NULL || !bsp_buzzer_get_status(&status)) {
        return false;
    }
    *settings = (app_sound_settings_t){.enabled = !sound.muted, .volume_percent = status.volume_percent};
    return true;
}

/**
 * \brief           Apply the shared volume and mute or unmute application tones
 * \param[in]       settings: Requested settings
 * \return          Whether the buzzer accepted the settings
 */
bool app_sound_set_settings(const app_sound_settings_t* settings) {
    if (settings == NULL || !bsp_buzzer_set_volume(settings->volume_percent)) {
        return false;
    }
    sound.muted = !settings->enabled;
    if (sound.muted || settings->volume_percent == 0U) {
        app_sound_cancel();
    }
    return true;
}

/**
 * \brief           Start a timed tone at the configured buzzer volume
 * \param[in]       frequency_hz: Tone frequency in hertz
 * \param[in]       duration_ms: Tone duration in milliseconds
 * \return          Whether the tone started
 */
bool app_sound_beep(uint32_t frequency_hz, uint32_t duration_ms) {
    bsp_buzzer_status_t status;

    if (sound.muted ||
        duration_ms == 0U ||
        duration_ms > APP_SOUND_MAX_DURATION_MS ||
        !bsp_buzzer_get_status(&status) ||
        status.volume_percent == 0U) {
        return false;
    }

    /* Respect manual CLI control. */
    if (!sound.active && status.enabled) {
        return false;
    }

    if (!bsp_buzzer_set_frequency(frequency_hz)) {
        return false;
    }

    if (!bsp_buzzer_set_enabled(true)) {
        (void)bsp_buzzer_set_frequency(status.frequency_hz);
        return false;
    }

    /* Preserve the previous setting only for the first tone.
     * Replacing a tone must not overwrite the saved frequency. */
    if (!sound.active) {
        sound.previous_frequency_hz = status.frequency_hz;
    }

    sound.started_ms = bsp_time_ms();
    sound.duration_ms = duration_ms;
    sound.active = true;

    return true;
}

void app_sound_cancel(void) {
    if (!sound.active) {
        return;
    }

    if (!bsp_buzzer_set_enabled(false)) {
        return;
    }

    sound.active = false;

    /* Restore the frequency configured before the tone. */
    (void)bsp_buzzer_set_frequency(sound.previous_frequency_hz);
}

void app_sound_process(void) {
    if (sound.active && (uint32_t)(bsp_time_ms() - sound.started_ms) >= sound.duration_ms) {
        app_sound_cancel();
    }
}
