#include "app_sound.h"

#include "bsp_buzzer.h"
#include "bsp_time.h"

#include <stddef.h>

static struct {
    uint16_t phases_left;           /*!< Includes the current phase. Odd means tone, even means gap. */
    bool configured;                /*!< The driver accepted an initial volume. */
    app_sound_settings_t committed; /*!< Only confirmed values are saved. */
    bool preview;                   /*!< Restore the committed volume after a sample tone. */
    uint32_t started_ms;
    uint32_t phase_ms;
    uint32_t previous_frequency_hz;
} sound;

/**
 * \brief           Read committed settings independently of any active preview
 * \param[out]      settings: Current settings on success
 * \return          Whether the settings could be read
 */
bool app_sound_get_settings(app_sound_settings_t* settings) {
    if (settings == NULL || !sound.configured) {
        return false;
    }
    *settings = sound.committed;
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
    sound.preview = false;
    sound.committed = *settings;
    sound.configured = true;
    if (!sound.committed.enabled || settings->volume_percent == 0U) {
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
    return app_sound_burst(frequency_hz, duration_ms, 1U);
}

/**
 * \brief           Start a group of pulses and retain the buzzer until the final tone ends
 * \param[in]       frequency_hz: Shared pitch in hertz
 * \param[in]       tone_ms: Length of one tone or gap in milliseconds
 * \param[in]       count: Number of tones, at least one
 * \return          Whether the first tone started
 */
bool app_sound_burst(uint32_t frequency_hz, uint32_t tone_ms, uint8_t count) {
    bsp_buzzer_status_t status;
    uint16_t phases;

    if (count == 0U || tone_ms == 0U) {
        return false;
    }
    phases = (uint16_t)(2U * count - 1U); /* No trailing gap. */
    if (tone_ms > APP_SOUND_MAX_DURATION_MS / phases) {
        return false;
    }

    if (sound.preview) {
        app_sound_cancel();
    }
    if (!sound.committed.enabled || !bsp_buzzer_get_status(&status) || status.volume_percent == 0U) {
        return false;
    }

    /* Respect manual CLI control. */
    if (sound.phases_left == 0U && status.enabled) {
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
    if (sound.phases_left == 0U) {
        sound.previous_frequency_hz = status.frequency_hz;
    }

    sound.started_ms = bsp_time_ms();
    sound.phase_ms = tone_ms;
    sound.phases_left = phases;

    return true;
}

/**
 * \brief           Play one volume sample without changing the saved sound settings
 * \param[in]       volume: Draft volume in percent
 * \param[in]       frequency_hz: Frequency of the button tone
 * \param[in]       duration_ms: Duration of the sample
 */
void app_sound_preview_volume(uint8_t volume, uint32_t frequency_hz, uint32_t duration_ms) {
    bsp_buzzer_status_t status;

    app_sound_cancel();
    if (!sound.committed.enabled ||
        volume == 0U ||
        !bsp_buzzer_get_status(&status) ||
        status.enabled ||
        !bsp_buzzer_set_volume(volume)) {
        return;
    }
    if (app_sound_beep(frequency_hz, duration_ms)) {
        sound.preview = true;
    } else {
        (void)bsp_buzzer_set_volume(sound.committed.volume_percent);
    }
}

/** \brief           End an application tone and release any temporary volume override */
void app_sound_cancel(void) {
    if (sound.phases_left == 0U) {
        return;
    }

    if (!bsp_buzzer_set_enabled(false)) {
        return;
    }

    sound.phases_left = 0U;
    if (sound.preview) {
        (void)bsp_buzzer_set_volume(sound.committed.volume_percent);
        sound.preview = false;
    }

    /* Restore the frequency configured before the tone. */
    (void)bsp_buzzer_set_frequency(sound.previous_frequency_hz);
}

/** \brief           Advance to the current tone or gap without replaying missed edges */
void app_sound_process(void) {
    uint32_t elapsed;
    uint32_t phases;

    if (sound.phases_left == 0U) {
        return;
    }
    elapsed = bsp_time_ms() - sound.started_ms;
    if (elapsed < sound.phase_ms) {
        return;
    }
    phases = elapsed / sound.phase_ms;
    if (phases >= sound.phases_left) {
        app_sound_cancel();
        return;
    }
    sound.started_ms += phases * sound.phase_ms;
    sound.phases_left = (uint16_t)(sound.phases_left - phases);
    if (!bsp_buzzer_set_enabled((sound.phases_left & 1U) != 0U)) {
        app_sound_cancel();
    }
}
