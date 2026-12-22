#include "app_bme280.h"
#include "app_config.h"
#include "bme280_port.h"
#include "bsp_i2c.h"
#include "bsp_time.h"

#include <stddef.h>

#define BME280_RETRY_INTERVAL_MS     1000U
#define BME280_BUS_RETRY_INTERVAL_MS 50U
#define BME280_FAILURE_LIMIT         3U

static const struct bme280_settings settings = {
    .osr_p = BME280_OVERSAMPLING_1X,
    .osr_t = BME280_OVERSAMPLING_1X,
    .osr_h = BME280_OVERSAMPLING_1X,
    .filter = BME280_FILTER_COEFF_OFF,
};

static struct bme280_dev sensor;
static bme280_port_t port;

static app_bme280_readings_t latest;

static enum {
    SAMPLE_IDLE,
    SAMPLE_START,
    SAMPLE_READ,
    SAMPLE_READY,
    SAMPLE_FAILED,
} phase;

static uint32_t measurement_delay_ms;
static uint32_t requested_ms;
static uint32_t last_start_ms;
static uint32_t last_poll_ms;
static uint32_t poll_interval_ms;

static uint8_t failures;
static bool initialized;

/* Return a retry interval for temporary transport unavailability.
 * Zero means the result is not a shared-bus deferral. */
static uint32_t prv_defer_interval_ms(ui2c_status_t status) {
    switch (status) {
        case UI2C_STATUS_BUSY:
        case UI2C_STATUS_BUS_BUSY:
        case UI2C_STATUS_ARBITRATION_LOST:
            return BME280_BUS_RETRY_INTERVAL_MS;

        case UI2C_STATUS_NOT_INITIALIZED:
            return BME280_RETRY_INTERVAL_MS;

        default:
            return 0U;
    }
}

static int8_t prv_init_sensor(void) {
    uint32_t delay_us;
    int8_t result;

    port = (bme280_port_t){
        .bus = bsp_i2c_bus(),
        .address = BME280_I2C_ADDR_PRIM,
        .time_ms = bsp_time_ms,
    };

    bme280_port_bind(&sensor, &port);

    result = bme280_init(&sensor);

    /* Try the secondary address only if the primary
     * address is absent or does not contain a BME280. */
    if (result == BME280_E_DEV_NOT_FOUND || port.status == UI2C_STATUS_NACK) {
        port.address = BME280_I2C_ADDR_SEC;
        result = bme280_init(&sensor);
    }

    if (result == BME280_OK) {
        result = bme280_set_sensor_settings(BME280_SEL_ALL_SETTINGS, &settings, &sensor);
    }

    if (result == BME280_OK) {
        result = bme280_cal_meas_delay(&delay_us, &settings);
    }

    if (result == BME280_OK) {
        /* Round up and cover the unknown phase of the millisecond tick. */
        measurement_delay_ms = delay_us / 1000U + (delay_us % 1000U != 0U) + 1U;
        initialized = true;
        failures = 0U;
    }

    return result;
}

/**
 * \brief           Share a recent result or queue one forced conversion for all consumers
 * \return          True while the request is pending, false for a cached result or a retry delay
 */
bool app_bme280_request(void) {
    if (phase == SAMPLE_IDLE) {
        requested_ms = bsp_time_ms();
        poll_interval_ms = 0U;
        phase = SAMPLE_START;
    }
    return phase == SAMPLE_START || phase == SAMPLE_READ;
}

/**
 * \brief           Service a single requested conversion without polling the bus while idle
 */
void app_bme280_process(void) {
    struct bme280_data data;
    uint32_t now;
    int8_t result;

    if (phase == SAMPLE_IDLE) {
        return;
    }
    now = bsp_time_ms();
    if (phase == SAMPLE_READY || phase == SAMPLE_FAILED) {
        if (now - last_poll_ms >= poll_interval_ms) {
            phase = SAMPLE_IDLE;
        }
        return;
    }
    if (now - requested_ms >= APP_CFG_BME280_REQUEST_TIMEOUT_MS) {
        /* Bound a shared-bus deferral without penalizing the sensor. */
        phase = SAMPLE_FAILED;
        last_poll_ms = now;
        poll_interval_ms = BME280_RETRY_INTERVAL_MS;
        return;
    }
    if ((uint32_t)(now - last_poll_ms) < poll_interval_ms) {
        return;
    }

    /* A busy bus defers the current phase, including an outstanding read. */
    if (ui2c_busy(bsp_i2c_bus())) {
        last_poll_ms = now;
        poll_interval_ms = BME280_BUS_RETRY_INTERVAL_MS;
        return;
    }

    if (phase == SAMPLE_READ) {
        result = bme280_get_sensor_data(BME280_ALL, &data, &sensor);
    } else {
        last_start_ms = now;
        result = initialized ? BME280_OK : prv_init_sensor();
        if (result == BME280_OK) {
            result = bme280_set_sensor_mode(BME280_POWERMODE_FORCED, &sensor);
        }
        if (result == BME280_OK) {
            phase = SAMPLE_READ;
            last_poll_ms = bsp_time_ms();
            poll_interval_ms = measurement_delay_ms;
            return;
        }
    }

    /*
     * The bus can become unavailable during a transaction
     * even when the initial availability check succeeds.
     */
    if (result != BME280_OK) {
        uint32_t delay = prv_defer_interval_ms(port.status);

        if (delay != 0U) {
            last_poll_ms = bsp_time_ms();
            poll_interval_ms = delay;
            if (port.status == UI2C_STATUS_NOT_INITIALIZED) {
                phase = SAMPLE_FAILED;
            }
            return;
        }
    }

    /* Keep the normal interval start-to-start, independent of conversion time. */
    last_poll_ms = last_start_ms;
    phase = result == BME280_OK ? SAMPLE_READY : SAMPLE_FAILED;
    if (phase == SAMPLE_READY) {
        latest = (app_bme280_readings_t){
            .temperature_centi_c = data.temperature,
            .pressure_centi_pa = data.pressure,
            .humidity_centi_percent = (data.humidity * 100U + 512U) / 1024U,
        };

        failures = 0U;
    } else if (initialized && ++failures >= BME280_FAILURE_LIMIT) {
        /*
         * Only actual measurement failures can invalidate
         * the cached Bosch configuration and calibration.
         */
        initialized = false;
        failures = 0U;
    }

    poll_interval_ms = initialized ? APP_CFG_BME280_SAMPLE_INTERVAL_MS : BME280_RETRY_INTERVAL_MS;
}

/**
 * \brief           Copy a cached sample without accessing the bus
 * \param[out]      out: Destination for all three readings
 * \return          True when a sample was copied
 */
bool app_bme280_get(app_bme280_readings_t* out) {
    if (out == NULL || phase != SAMPLE_READY) {
        return false;
    }
    *out = latest;
    return true;
}
