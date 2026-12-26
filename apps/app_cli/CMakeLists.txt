option(APP_CLI_DEVICE_COMMANDS "Include bme280, hv and buzzer shell commands" OFF)

add_library(app_cli STATIC)
include("${PROJECT_SOURCE_DIR}/cmake/modules/FirmwareVersion.cmake")
target_firmware_version(app_cli)

target_compile_definitions(app_cli PUBLIC APP_CLI_DEVICE_COMMANDS=$<BOOL:${APP_CLI_DEVICE_COMMANDS}>)

target_sources(app_cli
    PRIVATE
        src/app_cli.c
        src/app_cli_info.c
        src/app_cli_clock.c
        src/app_cli_display.c
        src/app_cli_ldr.c
        src/app_cli_light.c
)

target_include_directories(app_cli
    PUBLIC
        include
)

target_link_libraries(app_cli
    PUBLIC
        wsh_shell
    PRIVATE
        app_clock
        app_display
        app_settings
        app_ui
        app_light
        bsp
)

if(APP_CLI_DEVICE_COMMANDS)
    target_sources(app_cli PRIVATE
        src/app_cli_bme280.c
        src/app_cli_buzzer.c
        src/app_cli_hv.c
    )
    target_link_libraries(app_cli PRIVATE app_bme280 app_sound app_hv)
endif()
