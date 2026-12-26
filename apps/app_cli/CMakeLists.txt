add_library(app_cli STATIC)
include("${PROJECT_SOURCE_DIR}/cmake/modules/FirmwareVersion.cmake")
target_firmware_version(app_cli)

# Keep the former command modules as migration references outside the firmware.
target_sources(app_cli
    PRIVATE
        src/app_cli.c
        src/app_cli_info.c
        src/app_cli_dashboard.c
)

target_include_directories(app_cli
    PUBLIC
        include
)

target_link_libraries(app_cli
    PUBLIC
        wsh_shell
    PRIVATE
        app_alarm
        app_bme280
        app_clock
        app_display
        app_hv
        app_input
        app_light
        app_settings
        app_sound
        app_ui
        bsp
)
