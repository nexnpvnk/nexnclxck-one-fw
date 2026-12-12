add_library(app_cli STATIC)

target_sources(app_cli
    PRIVATE
        src/app_cli.c
        src/app_cli_info.c
        src/app_cli_clock.c
        src/app_cli_bme280.c
        src/app_cli_buzzer.c
        src/app_cli_hv.c
        src/app_cli_display.c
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
        app_bme280
        app_sound
        app_hv
        app_display
        app_ui
        app_light
        bsp
)
