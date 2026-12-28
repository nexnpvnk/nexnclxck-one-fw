# Сборка и зависимости

[MCU Template](README.md) · [Документация](../README.md)

## Сборка из корня репозитория

Требуются CMake 3.22+, Ninja и Arm GNU Toolchain (`arm-none-eabi-*`) в PATH.
OpenOCD и ST-Link нужны для целей загрузки и отладки.

```powershell
git submodule update --init --recursive
cmake --preset Release
cmake --build --preset Release
```

Для Debug замените `Release` на `Debug` в обеих командах CMake.
[Пресеты](../../CMakePresets.json) используют Ninja и отдельные каталоги
`build/Release/` и `build/Debug/`. Первая команда CMake конфигурирует проект,
вторая создаёт ELF, BIN, Intel HEX и карту линковки. Прошивка платы в эти шаги не входит.

| Пресет | Флаги C | Назначение |
| --- | --- | --- |
| `Debug` | `-Og -g3` | Отладочная информация |
| `Release` | `-Os -g0` | Оптимизация по размеру и LTO при поддержке инструментов |

## Как устроена сборка

[Корневой CMakeLists.txt](../../CMakeLists.txt) задаёт C11 с расширениями,
проверяет поддержку IPO для Release и включает экспорт `compile_commands.json`.
[Файл toolchain](../../cmake/gcc-arm-none-eabi.cmake) задаёт Cortex-M0,
раздельные секции функций и данных, `nano.specs`, удаление неиспользуемых секций
и вывод расхода памяти.

Линкер создаёт `nexnclxck-one-fw.elf` и карту `nexnclxck-one-fw.map`.
После успешной линковки CMake вызывает `CMAKE_OBJCOPY` из выбранного набора
инструментов и сохраняет рядом с ELF два образа прошивки — двоичный
`nexnclxck-one-fw.bin` и `nexnclxck-one-fw.hex` в формате Intel HEX.
Оба файла объявлены в `BYPRODUCTS`, поэтому Ninja учитывает их при очистке и
восстанавливает при следующей сборке, если один из них удалён.

[Платформенная часть](../../cmake/platform/CMakeLists.txt) подключается к образу
вместе с [BSP](../../bsp/CMakeLists.txt). Для BSP используется объектная библиотека
`OBJECT`, чтобы объектные файлы с хуками попадали напрямую в итоговую линковку.
[Приложения](../../apps/CMakeLists.txt) объявляют собственные цели и зависимости.
Для этой платы дополнение к сценарию линковки проверяет
[границу страницы настроек](../firmware/settings-storage.md#размещение-в-памяти).

При сборке `app_cli` CMake читает [`VERSION`](../../VERSION) и состояние Git.
Файл `build/<пресет>/generated/firmware_version.h` появляется при первой
сборке этой цели. [Правила версионирования](versioning.md) описывают
макросы и поведение сборки без Git.

## Зависимости

Список источников хранится в [.gitmodules](../../.gitmodules).
Обычная команда `git submodule update --init --recursive` восстанавливает
зафиксированные в репозитории ревизии. Состав образа определяют цели CMake.

| Подмодуль | Назначение в этой конфигурации |
| --- | --- |
| `lwrb`, `lwbtn` | Кольцевой буфер и обработка кнопок |
| `ui2c` | Общая шина I2C с отдельным портом MCU |
| `bme280` | Bosch SensorAPI с целочисленной компенсацией `BME280_64BIT_ENABLE` |
| `wsh-shell` | Оболочка с локальным [адаптером](../../components/wsh-shell-integration/) |
| `microlog` | Библиотека журналирования |
| `tools/c-code-style` | [Стиль C](coding-style.md) и инструменты разработки |

## OpenOCD

[Модуль CMake](../../cmake/modules/OpenOCD.cmake) подключает
[конфигурацию платы](../../debug/openocd/board.cfg). Путь к исполняемому файлу
задаёт `OPENOCD_EXECUTABLE`. По умолчанию используется `openocd` из PATH.

| Цель | Действие |
| --- | --- |
| `flash` | Собрать выбранный образ, записать его, проверить и перезапустить MCU |
| `reset` | Перезапустить MCU |
| `erase` | Стереть **всю Flash**, включая сохранённые настройки, и проверить стирание |
