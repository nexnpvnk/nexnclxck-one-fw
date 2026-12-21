add_library(app_settings STATIC src/app_settings.c)
target_include_directories(app_settings PUBLIC include)
target_link_libraries(app_settings PRIVATE app_clock app_display app_hv app_light app_sound bsp)
