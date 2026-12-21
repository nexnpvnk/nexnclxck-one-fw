add_library(app_main STATIC)

target_sources(app_main
    PRIVATE
        src/app_main.c
)

target_include_directories(app_main
    PUBLIC
        include
)

target_link_libraries(app_main
    PRIVATE
        bsp
        wsh_shell_integration
        microlog
        app_hv
        app_cli
        app_bme280
        app_sound
        app_clock
        app_light
        app_display
        app_alarm
        app_settings
        app_ui
        app_input
)
