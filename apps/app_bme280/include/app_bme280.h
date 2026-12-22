#ifndef APP_BME280_H
#define APP_BME280_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t temperature_centi_c;
    uint32_t pressure_centi_pa;
    uint32_t humidity_centi_percent;
} app_bme280_readings_t;

/* Foreground only. Request a sample without I/O. True while acquisition is
 * pending. False means a recent result or an error is available via get(). */
bool app_bme280_request(void);

/* Service a pending request and expire cached results. Only this call uses I2C. */
void app_bme280_process(void);

/* Copy a recent sample without requesting another. On false, out is unchanged. */
bool app_bme280_get(app_bme280_readings_t* out);

#ifdef __cplusplus
}
#endif

#endif /* APP_BME280_H */
