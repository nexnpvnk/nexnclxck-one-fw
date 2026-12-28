# nexnclxck-one-fw

[English](README.md) · [Документация](docs/README.md)

Прошивка часов на газоразрядных индикаторах с STM32F051R8
(64 КиБ Flash, 8 КиБ RAM). Часы настраиваются четырьмя кнопками, имеют поддержку таймера,
ежедневного будильника, отключаемого часового сигнала, автопоказа,
ночного режима, прогона катодов, подсветку WS2812 и опциональный датчик BME280.
Параллельно на этом проекте отрабатывается шаблон для разработки под MCU.

| Исполнение | Цифровые лампы | Точки | Время | Дата |
| --- | --- | --- | --- | --- |
| Базовое | 4 | 2 | ЧЧ:ММ | ДД.ММ |
| Extended (Premium) | 6 | 4 | ЧЧ:ММ:СС | ДД.ММ.ГГ |

Активный [профиль платы](apps/app_display/src/display_profile.c) рассчитан на Extended
с шестью ИН-12Б и четырьмя ИНС-1. Для базовой версии есть
[пример раскладки](docs/firmware/display-profiles.md#базовая-плата-с-четырьмя-лампами).
При подготовке профиля укажите фактическую разводку платы.

## Документация

- [Владельцу часов](docs/product/README.md) — установка времени, [коды меню](docs/product/settings.md) и сброс настроек.
- [Прошивка](docs/firmware/README.md) — архитектура, периферия, хранение настроек и [консоль UART](docs/firmware/cli.md).
- [MCU Template](docs/template/README.md) — структура проекта, сборка, стиль C,
  [версии и правила коммитов](docs/template/versioning.md).

## Сборка

Требуются CMake 3.22+, Ninja и Arm GNU Toolchain (`arm-none-eabi-*` в PATH).

```powershell
git submodule update --init --recursive
cmake --preset Release
cmake --build --preset Release
```

В `build/Release/` появятся `nexnclxck-one-fw.elf`, `nexnclxck-one-fw.bin`,
`nexnclxck-one-fw.hex` и `nexnclxck-one-fw.map`. Последний 1 КиБ Flash
отведён под настройки. В [руководстве по сборке](docs/template/build-system.md)
описаны Debug, зависимости и цели OpenOCD.

[Лицензия](LICENSE)
