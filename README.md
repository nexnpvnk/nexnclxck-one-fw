# nexnclxck-one-fw

[Русский](README_RU.md) · [Documentation in Russian](docs/README.md)

Nixie clock firmware for the STM32F051R8 (64 KiB Flash, 8 KiB RAM).
The clock supports button controls, a countdown timer, a daily alarm,
an optional hourly chime, automatic screen cycling, night mode,
cathode exercise, WS2812 lighting and an optional BME280 sensor.
The repository also documents the MCU project template being developed alongside the clock.

| Edition | Digit tubes | Separator lamps | Time | Date |
| --- | --- | --- | --- | --- |
| Base | 4 | 2 | HH:MM | DD.MM |
| Extended (Premium) | 6 | 4 | HH:MM:SS | DD.MM.YY |

The active [board profile](apps/app_display/src/display_profile.c) targets Extended
with six IN-12B tubes and four INS-1 lamps. The [four-tube example](docs/firmware/display-profiles.md#базовая-плата-с-четырьмя-лампами)
describes the layout. Supply the actual board wiring when defining a Base profile.

## Documentation

- [Owner guide](docs/product/README.md) covers time setting, [menu codes](docs/product/settings.md) and factory reset.
- [Firmware](docs/firmware/README.md) covers architecture, hardware, settings and the [UART console](docs/firmware/cli.md).
- [MCU Template](docs/template/README.md) covers project structure, builds, C style,
  [versioning and Conventional Commits](docs/template/versioning.md).

## Build

Install CMake 3.22+, Ninja and Arm GNU Toolchain. Make sure `arm-none-eabi-*` is on PATH.

```powershell
git submodule update --init --recursive
cmake --preset Release
cmake --build --preset Release
```

The build creates `nexnclxck-one-fw.elf`, `nexnclxck-one-fw.bin`,
`nexnclxck-one-fw.hex` and `nexnclxck-one-fw.map` in `build/Release/`. The last 1 KiB of Flash
is reserved for settings. See [build instructions](docs/template/build-system.md)
for Debug, dependencies and OpenOCD.

[License](LICENSE)
