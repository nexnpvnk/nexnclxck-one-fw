#ifndef APP_HV_H
#define APP_HV_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_HV_MIN_VOLTAGE_V 170U
#define APP_HV_MAX_VOLTAGE_V 220U

typedef enum {
    APP_HV_OFF = 0,
    APP_HV_STARTING,
    APP_HV_RUNNING,
    APP_HV_FAULT,
} app_hv_state_t;

typedef enum {
    APP_HV_FAULT_NONE = 0,
    APP_HV_FAULT_INIT = 1,
    APP_HV_FAULT_BSP = 2,
    APP_HV_FAULT_NO_REGULATION = 4,
} app_hv_fault_t;

typedef struct {
    uint32_t voltage_mv;
    uint32_t filtered_mv;
    uint32_t samples;
    uint32_t pwm_frequency_hz;
    uint16_t adc_raw;
    uint16_t target_v;
    uint16_t duty_permille;
    uint16_t duty_limit_permille;
    app_hv_state_t state;
    app_hv_fault_t fault;
    uint8_t bsp_fault;
    bool pwm_available;
    bool requested_enabled;
} app_hv_status_t;

/* Request automatic startup. Settings may replace the default target before the first process call. */
bool app_hv_init(void);
/* True once this enable cycle has qualified, including subsequent regulation transients. */
bool app_hv_process(void);
/* Stop regulation across a Flash stall. Preserve the request and all latched faults. */
void app_hv_pause_for_flash(void);
/* Pair with every pause, including a failed Flash write. Restart stays deferred. */
void app_hv_resume_after_flash(void);
bool app_hv_set_voltage(uint16_t voltage_v);
/* Runtime PWM change; preserves target, PI state and requested enable state. */
bool app_hv_set_frequency(uint32_t frequency_hz);
/* Enable requests immediate start and automatic retry; disable cancels both. */
bool app_hv_set_enabled(bool enabled);
bool app_hv_get_status(app_hv_status_t* status);

#ifdef __cplusplus
}
#endif

#endif /* APP_HV_H */
