# nexnclxck-one-fw

[English](README.md) · [Документация](docs/README.md)

Прошивка часов **nexnclxck ONE** на газоразрядных индикаторах.
Контроллер STM32F051R8 располагает 64 КиБ Flash и 8 КиБ RAM.

Четыре кнопки управляют временем, будильником, таймером и подсветкой.
Часы могут подавать сигнал каждый час, менять яркость в зависимости от освещения
и приглушать лампы ночью. С датчиком BME280 к показу времени и даты добавляются
температура, влажность и давление.

[Выставить время](docs/product/README.md#как-выставить-время-и-дату) · [Найти код меню](docs/product/settings.md#разделы-меню) · [Собрать прошивку](#сборка)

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

В `build/Release/` появятся [четыре файла](docs/template/build-system.md#результаты-сборки)
с именем `nexnclxck-one-fw` и расширениями `.elf`, `.bin`, `.hex` и `.map`.
Последний [1 КиБ Flash](docs/firmware/settings-storage.md#размещение-в-памяти) отведён под настройки.

[Сборка Debug](docs/template/build-system.md#сборка-из-корня-репозитория) · [OpenOCD](docs/template/build-system.md#openocd) · [Подготовка выпуска](docs/template/versioning.md#как-выпустить-прошивку)

[Лицензия](LICENSE)
