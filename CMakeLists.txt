cmake_minimum_required(VERSION 3.22)

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME nexnclxck-one-fw)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME} LANGUAGES C ASM)

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)

    check_ipo_supported(
        RESULT IPO_SUPPORTED
        OUTPUT IPO_ERROR
        LANGUAGES C
    )

    if(IPO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    else()
        message(WARNING "IPO/LTO is not supported: ${IPO_ERROR}")
    endif()
endif()

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

target_link_options(${CMAKE_PROJECT_NAME}
    PRIVATE
        "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/cmake/settings.ld"
        -Wl,-u,_fstat
        -Wl,-u,_isatty
)
set_property(TARGET ${CMAKE_PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/settings.ld")

#
# Platform / vendor
#
add_subdirectory(cmake/platform)

#
# Components
#
add_subdirectory(components/lwrb/lwrb)
add_subdirectory(components/ui2c)
add_subdirectory(ports/ui2c/stm32f0)
# Unmodified Bosch SensorAPI; the board/application adapter lives in app_bme280.
add_library(bme280_bosch STATIC components/bme280/bme280.c)
target_include_directories(bme280_bosch PUBLIC components/bme280)
target_compile_definitions(bme280_bosch PUBLIC BME280_64BIT_ENABLE)
target_compile_options(bme280_bosch PRIVATE $<$<C_COMPILER_ID:GNU,Clang>:-ffunction-sections>)
# The register backend needs only the device headers, not the vendor HAL.
target_include_directories(ui2c_stm32f0 PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/Drivers/CMSIS/Device/ST/STM32F0xx/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/Drivers/CMSIS/Include
)
target_compile_definitions(ui2c_stm32f0 PUBLIC STM32F051x8)

add_library(microlog STATIC
    components/microlog/src/ulog.c
    components/microlog/extensions/ulog_syslog.c
)

target_include_directories(microlog PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/components/microlog/include
    ${CMAKE_CURRENT_SOURCE_DIR}/components/microlog/extensions
)

target_compile_definitions(microlog PUBLIC
    ULOG_BUILD_COLOR=1
    ULOG_BUILD_PREFIX_SIZE=64
    ULOG_BUILD_SOURCE_LOCATION=0
    ULOG_BUILD_LEVEL_SHORT=0

    ULOG_BUILD_TIME=0

    ULOG_BUILD_TOPICS_MODE=1
    ULOG_BUILD_TOPICS_STATIC_NUM=2

    ULOG_BUILD_EXTRA_OUTPUTS=0
    ULOG_BUILD_DYNAMIC_CONFIG=0
    ULOG_BUILD_WARN_NOT_ENABLED=0
)

set(LWBTN_OPTS_FILE
    "${CMAKE_CURRENT_SOURCE_DIR}/apps/app_input/include/lwbtn_opts.h"
)

add_subdirectory(components/lwbtn/lwbtn)
add_subdirectory(components/ledfx)
add_subdirectory(components/nixie)

#
# Board support
#
add_subdirectory(bsp)

#
# Integrations
#
add_subdirectory(components/wsh-shell-integration)

#
# Applications
#
add_subdirectory(apps)

#
# Firmware composition
#
target_link_libraries(${CMAKE_PROJECT_NAME}
    platform
    bsp
    app_main
)

add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
    BYPRODUCTS
        "${CMAKE_PROJECT_NAME}.bin"
        "${CMAKE_PROJECT_NAME}.hex"
    COMMAND "${CMAKE_OBJCOPY}" -O binary "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>" "${CMAKE_PROJECT_NAME}.bin"
    COMMAND "${CMAKE_OBJCOPY}" -O ihex "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>" "${CMAKE_PROJECT_NAME}.hex"
    COMMENT "Generating BIN and Intel HEX firmware images"
    VERBATIM
)

#
# Debug / programming
#
include(cmake/modules/OpenOCD.cmake)

add_openocd_targets(
    ${CMAKE_PROJECT_NAME}
    "${CMAKE_SOURCE_DIR}/debug/openocd/board.cfg"
)
