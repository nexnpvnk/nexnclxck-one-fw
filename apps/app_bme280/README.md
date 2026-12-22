# app_bme280

Модуль опрашивает BME280 по запросу экрана или консоли через Bosch SensorAPI и общую шину ui2c.
`app_bme280_request()` запрашивает измерение, `app_bme280_process()` обслуживает его
в основном цикле, `app_bme280_get()` копирует свежий результат без обращения к I2C.

- [Измерения, доступность показаний и обработка ошибок](../../docs/firmware/environment.md)
- [Параметры I2C в BSP](../../docs/firmware/hardware.md#i2c-и-buzzer)
- [Опциональные команды диагностики](../../docs/firmware/cli.md#дополнительные-команды)

[Карта прошивки](../../docs/firmware/README.md)
