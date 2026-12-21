add_library(app_alarm STATIC src/app_alarm.c)
target_include_directories(app_alarm PUBLIC include)
target_link_libraries(app_alarm PRIVATE app_clock app_settings app_sound bsp)
