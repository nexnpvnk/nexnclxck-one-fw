add_library(app_ui STATIC src/app_ui.c src/app_ui_menu.c src/app_ui_effects.c)
target_include_directories(app_ui PUBLIC include)
target_link_libraries(app_ui PUBLIC nixie app_settings PRIVATE app_alarm app_display app_clock app_bme280 app_hv app_light app_sound bsp)
