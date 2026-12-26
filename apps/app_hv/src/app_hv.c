
#include "app_hv.h"

#include "app_config.h"
#include "bsp_hv.h"
#include "bsp_time.h"

#include <stddef.h>

/*
 * Control runs on every valid, PWM-aligned ADC sample (nominally 1 kHz).
 *
 * Duty uses Q16 permille; gains refer to 0.1 V, calculations retain millivolts.
 * Constant PI: Kp = 80 permille/V, Ki = 1250 permille/(V*s).
 * Gains were measured on the board; there is no gain scheduling or slew limit.
 */
#define HV_CONTROL_RATE_HZ    BSP_HV_SAMPLE_RATE_HZ
#define HV_FILTER_SHIFT       1U

#define HV_KP_Q16             524288L
#define HV_KI_Q16             (8192000L / (int32_t)HV_CONTROL_RATE_HZ)

#define HV_REGULATION_BAND_MV 3000U
#define HV_SETTLE_STEPS       (HV_CONTROL_RATE_HZ / 20U) /* 50 ms within the band. */
#define HV_START_TIMEOUT_MS   20000U
#define HV_RETRY_DELAY_MS     1000U

_Static_assert(
    APP_CFG_HV_TARGET_V >= APP_HV_MIN_VOLTAGE_V && APP_CFG_HV_TARGET_V <= APP_HV_MAX_VOLTAGE_V,
    "The startup voltage must be within the regulator range"
);
_Static_assert(HV_CONTROL_RATE_HZ > 0U, "Control requires a nonzero ADC rate");
_Static_assert(
    HV_CONTROL_RATE_HZ % 20U == 0U && HV_SETTLE_STEPS > 0U && HV_SETTLE_STEPS <= UINT16_MAX,
    "The 50 ms settling interval must be exact and fit its 16-bit counter"
);
_Static_assert(HV_KI_Q16 > 0L, "The selected control rate must retain a nonzero integral gain");
_Static_assert(
    ((uint64_t)APP_HV_MAX_VOLTAGE_V * 10U + 1U) * HV_KP_Q16 + 1000U * 65536U <= INT32_MAX,
    "Proportional output plus the integral limit must fit 32 bits"
);
_Static_assert(
    ((uint64_t)APP_HV_MAX_VOLTAGE_V * 10U + 1U) * HV_KI_Q16 + 1000U * 65536U <= INT32_MAX,
    "Integral update plus the integral limit must fit 32 bits"
);

static struct {
    volatile app_hv_state_t state;
    volatile app_hv_fault_t fault;

    volatile uint16_t target_v;
    volatile uint32_t filtered_mv;

    uint32_t active_goal_mv;
    uint32_t start_ms;

    int32_t integral_q16;

    uint16_t duty_limit_pm;
    uint16_t settle_steps;

    volatile uint32_t last_attempt_ms;
    bool requested_enabled;
    bool initialized;
    volatile bool have_sample;
    volatile bool display_ready;
} hv;

static void prv_trip(app_hv_fault_t reason) {
    if (hv.state != APP_HV_FAULT) {
        hv.fault = reason;
        hv.last_attempt_ms = bsp_time_ms();
    }

    hv.state = APP_HV_FAULT;
    hv.display_ready = false;
    (void)bsp_hv_set_enabled(false);

    hv.integral_q16 = 0;
}

static void prv_control_step(void) {
    uint32_t goal_mv = (uint32_t)hv.target_v * 1000U;

    /* A new target starts a transition, preserving the operating integral.
     * Negative error reduces P immediately and unwinds I without a restart at zero. */
    if (goal_mv != hv.active_goal_mv) {
        hv.active_goal_mv = goal_mv;
        hv.start_ms = bsp_time_ms();
        hv.settle_steps = 0U;
        hv.state = APP_HV_STARTING;
    }

    /*
     * Positional PI, using the full target immediately (no soft start):
     * u[k] = Kp * e[k] + I[k], I[k] = I[k-1] + Ki * e[k].
     *
     * Keep the integral separate from the applied duty. There is no duty
     * slew limiter to discard one half of the proportional response.
     */
    int32_t error_mv = (int32_t)goal_mv - (int32_t)hv.filtered_mv;
    /* Split before multiplication to retain millivolts without overflowing
     * at large startup errors or needing 64-bit division in the ADC IRQ. */
    int32_t proportional_q16 = (error_mv / 100L) * HV_KP_Q16 + ((error_mv % 100L) * HV_KP_Q16) / 100L;
    int32_t limit_q16 = (int32_t)hv.duty_limit_pm * 65536L;
    int32_t integral_q16 = hv.integral_q16 + (error_mv / 100L) * HV_KI_Q16 + ((error_mv % 100L) * HV_KI_Q16) / 100L;

    /* The steady-state duty is nonnegative and cannot exceed the BSP limit. */
    if (integral_q16 < 0) {
        integral_q16 = 0;
    } else if (integral_q16 > limit_q16) {
        integral_q16 = limit_q16;
    }

    int32_t duty_q16 = proportional_q16 + integral_q16;

    /* Freeze integration only when the error drives the output further
     * into saturation. Integration in the recovery direction is allowed. */
    if ((duty_q16 > limit_q16 && error_mv > 0) || (duty_q16 < 0 && error_mv < 0)) {
        duty_q16 = proportional_q16 + hv.integral_q16;
    } else {
        hv.integral_q16 = integral_q16;
    }

    if (duty_q16 < 0) {
        duty_q16 = 0;
    } else if (duty_q16 > limit_q16) {
        duty_q16 = limit_q16;
    }

    /* Q16 permille -> Q16 fraction; BSP rounds directly to the PWM timer tick. */
    if (!bsp_hv_set_duty_q16(((uint32_t)duty_q16 + 500U) / 1000U)) {
        prv_trip(APP_HV_FAULT_BSP);
        return;
    }

    if (hv.filtered_mv + HV_REGULATION_BAND_MV >= goal_mv && hv.filtered_mv <= goal_mv + HV_REGULATION_BAND_MV) {
        if (hv.state == APP_HV_STARTING) {
            if (++hv.settle_steps >= HV_SETTLE_STEPS) {
                hv.state = APP_HV_RUNNING;
                hv.display_ready = true;
            }
        }
    } else {
        hv.settle_steps = 0U;
        if (hv.state == APP_HV_RUNNING) {
            hv.state = APP_HV_STARTING;
            hv.start_ms = bsp_time_ms();
        }
    }
}

/* Called from ADC interrupt context at BSP_HV_SAMPLE_RATE_HZ. */
static void prv_on_sample(uint32_t voltage_mv, bsp_hv_fault_t fault, bool valid, void* arg) {
    (void)arg;

    if (valid) {
        if (!hv.have_sample) {
            hv.filtered_mv = voltage_mv;
            hv.have_sample = true;
        } else {
            int32_t delta = (int32_t)voltage_mv - (int32_t)hv.filtered_mv;
            hv.filtered_mv = (uint32_t)((int32_t)hv.filtered_mv + delta / (1L << HV_FILTER_SHIFT));
        }
    }

    if (hv.state != APP_HV_STARTING && hv.state != APP_HV_RUNNING) {
        return;
    }

    if (fault != BSP_HV_FAULT_NONE) {
        prv_trip(APP_HV_FAULT_BSP);
        return;
    }

    if (valid) {
        prv_control_step();
    } else {
        hv.settle_steps = 0U;
    }

    /* Allow the last sample to qualify. Invalid samples cannot extend the deadline. */
    if (hv.state == APP_HV_STARTING && (uint32_t)(bsp_time_ms() - hv.start_ms) >= HV_START_TIMEOUT_MS) {
        prv_trip(APP_HV_FAULT_NO_REGULATION);
    }
}

/* Foreground only. OFF/FAULT keeps ADC control inactive until all PI state is ready. */
static bool prv_start(void) {
    if (!hv.have_sample) {
        return false;
    }

    bsp_hv_status_t status;
    if (!bsp_hv_get_status(&status)) {
        return false;
    }
    if (status.enabled &&
        status.fault == BSP_HV_FAULT_NONE &&
        (hv.state == APP_HV_STARTING || hv.state == APP_HV_RUNNING)) {
        return true;
    }

    /* A BSP trip can precede foreground fault processing. */
    if (hv.state == APP_HV_STARTING || hv.state == APP_HV_RUNNING) {
        prv_trip(APP_HV_FAULT_BSP);
    }

    if (!bsp_hv_set_enabled(true)) {
        return false;
    }

    hv.integral_q16 = 0;
    hv.start_ms = bsp_time_ms();
    hv.settle_steps = 0U;

    hv.active_goal_mv = (uint32_t)hv.target_v * 1000U;

    hv.fault = APP_HV_FAULT_NONE;
    hv.state = APP_HV_STARTING;

    return true;
}

bool app_hv_init(void) {
    if (hv.initialized) {
        return true;
    }

    hv.state = APP_HV_OFF;
    hv.fault = APP_HV_FAULT_NONE;
    hv.target_v = APP_CFG_HV_TARGET_V;

    if (!bsp_hv_init(prv_on_sample, NULL)) {
        hv.state = APP_HV_FAULT;
        hv.fault = APP_HV_FAULT_INIT;
        return false;
    }

    bsp_hv_status_t status;

    if (!bsp_hv_get_status(&status)) {
        hv.state = APP_HV_FAULT;
        hv.fault = APP_HV_FAULT_INIT;
        return false;
    }

    hv.duty_limit_pm = status.duty_limit_permille;
    hv.requested_enabled = true;
    /* The first foreground pass with an ADC sample may start immediately. */
    hv.last_attempt_ms = bsp_time_ms() - HV_RETRY_DELAY_MS;
    hv.initialized = true;

    return true;
}

/**
 * \brief           Handle BSP faults and pending starts in the foreground
 * \return          Display permission earned by reaching RUNNING since the last stop or trip
 */
bool app_hv_process(void) {
    bsp_hv_fault_t fault;
    uint32_t now;

    if (!hv.initialized) {
        return false;
    }

    fault = bsp_hv_get_fault();
    if (fault != BSP_HV_FAULT_NONE && hv.state != APP_HV_FAULT) {
        prv_trip(APP_HV_FAULT_BSP);
    }

    if (hv.state == APP_HV_STARTING || hv.state == APP_HV_RUNNING) {
        return hv.display_ready;
    }

    /* Never automatically undo an explicit shutdown or retry failed setup. */
    if (!hv.requested_enabled ||
        !hv.have_sample ||
        (fault != BSP_HV_FAULT_NONE && fault != BSP_HV_FAULT_OVERVOLTAGE && fault != BSP_HV_FAULT_TIMEOUT)) {
        return false;
    }

    now = bsp_time_ms();
    if ((uint32_t)(now - hv.last_attempt_ms) >= HV_RETRY_DELAY_MS) {
        hv.last_attempt_ms = now;
        (void)prv_start(); /* BSP checks fresh ADC, OVP and PWM readiness. */
    }
    return false;
}

/**
 * \brief           Stop PWM before a Flash write without cancelling the requested start
 */
void app_hv_pause_for_flash(void) {
    if (hv.state == APP_HV_RUNNING || hv.state == APP_HV_STARTING) {
        (void)app_hv_set_enabled(false);
        hv.requested_enabled = true;
        if (hv.state == APP_HV_OFF) {
            hv.last_attempt_ms = bsp_time_ms() - HV_RETRY_DELAY_MS;
        }
    }
}

/** \brief           Require fresh feedback after Flash, including for a queued or manual start */
void app_hv_resume_after_flash(void) {
    bsp_hv_invalidate_feedback();
    /* Clear last so an IRQ before the sequence barrier cannot seed the filter. */
    hv.have_sample = false;
}

bool app_hv_set_voltage(uint16_t voltage_v) {
    if (!hv.initialized || voltage_v < APP_HV_MIN_VOLTAGE_V || voltage_v > APP_HV_MAX_VOLTAGE_V) {
        return false;
    }

    hv.target_v = voltage_v;
    return true;
}

bool app_hv_set_frequency(uint32_t frequency_hz) {
    return hv.initialized && bsp_hv_set_frequency(frequency_hz);
}

bool app_hv_set_enabled(bool enabled) {
    if (!hv.initialized) {
        return false;
    }

    hv.requested_enabled = enabled;
    if (!enabled) {
        if (hv.state != APP_HV_FAULT) {
            hv.state = APP_HV_OFF;
        }
        hv.display_ready = false;

        (void)bsp_hv_set_enabled(false);

        hv.integral_q16 = 0;
        hv.settle_steps = 0U;

        return true;
    }

    hv.last_attempt_ms = bsp_time_ms();
    (void)prv_start(); /* If not ready yet, the accepted request remains queued. */
    return true;
}

bool app_hv_get_status(app_hv_status_t* status) {
    if (status == NULL || !hv.initialized) {
        return false;
    }

    bsp_hv_status_t hw;

    if (!bsp_hv_get_status(&hw)) {
        return false;
    }

    status->voltage_mv = hw.voltage_mv;
    status->filtered_mv = hv.filtered_mv;

    status->samples = hw.samples;
    status->pwm_frequency_hz = hw.pwm_frequency_hz;
    status->adc_raw = hw.adc_raw;

    status->target_v = hv.target_v;
    status->duty_permille = hw.duty_permille;
    status->duty_limit_permille = hw.duty_limit_permille;

    status->state = hv.state;
    status->fault = hv.fault;
    status->bsp_fault = (uint8_t)hw.fault;
    status->pwm_available = hw.pwm_available;
    status->requested_enabled = hv.requested_enabled;

    return true;
}
