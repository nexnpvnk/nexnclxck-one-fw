#
# BSP is an OBJECT library to ensure linker hooks are included
# directly in the final firmware image.
#

add_library(bsp OBJECT)

target_sources(bsp
    PRIVATE
        src/bsp_uart.c
        src/bsp_stdio.c
        src/bsp_i2c.c
        src/bsp_time.c
        src/bsp_settings.c
        src/bsp_rtc.c
        src/bsp_buzzer.c
        src/bsp_buttons.c
        src/bsp_ws2812.c
        src/bsp_adc.c
        src/bsp_hv.c
        src/bsp_ldr.c
        src/bsp_nixie.c
        src/bsp_board.c
)

target_include_directories(bsp
    PUBLIC
        include
)

target_link_libraries(bsp
    PRIVATE
        platform
        lwrb
        ui2c_stm32f0
)

# Public board APIs expose portable I2C and nixie types.
target_link_libraries(bsp PUBLIC ui2c nixie)
