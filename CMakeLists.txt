cmake_minimum_required(VERSION 3.28)

# Kvasir_SDK: KVASIR_ROOT (variable or environment), else the checkout next to this repository, else fetched; the chip
# package and kvasir_devices the same way (kvasir_locate: Kvasir_SDK cmake/kvasir_locate.cmake)
if(NOT KVASIR_ROOT AND DEFINED ENV{KVASIR_ROOT})
    set(KVASIR_ROOT "$ENV{KVASIR_ROOT}")
endif()
if(NOT KVASIR_ROOT AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../Kvasir_SDK/cmake/kvasir_locate.cmake")
    get_filename_component(KVASIR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../Kvasir_SDK" ABSOLUTE)
elseif(NOT KVASIR_ROOT)
    include(FetchContent)
    FetchContent_Declare(
        kvasir_sdk
        GIT_REPOSITORY https://github.com/kvasir-io/Kvasir_SDK.git
        GIT_TAG master
        GIT_SHALLOW TRUE
        GIT_SUBMODULES "" SOURCE_SUBDIR fetch-only)
    FetchContent_MakeAvailable(kvasir_sdk)
    set(KVASIR_ROOT "${kvasir_sdk_SOURCE_DIR}")
endif()
include("${KVASIR_ROOT}/cmake/kvasir_locate.cmake")
kvasir_locate(USE_ENVIRONMENT SDK_SUBMODULES ALL CHIP chip_stm32f413 DEVICES)

include(${KVASIR_ROOT}/cmake/kvasir.cmake)

# kvasir_devices: the firmware's own drivers (Ltc2641, Ltc2400); chip_stm32f413 uses none (its chip.cmake has no
# DEVICES). Found by kvasir_locate above (kvasir_resolve_root keeps it and caches it); util.cmake adds it after
# project().
kvasir_resolve_root(KVASIR_DEVICES_ROOT kvasir_devices)
kvasir_add_package(${KVASIR_DEVICES_ROOT} kvasir_devices kvasir_devices)

project(
    "psu302"
    VERSION 0.1.0
    DESCRIPTION "Firmware of the 302 PSU channel module (STM32F413RG) on Kvasir")

include(${KVASIR_ROOT}/cmake/util.cmake)

# Every main goes through psu302_main: its umbrella target (`cmake --build build --target blink`) and the per-variant
# umbrellas all_<variant> that `just build-all` builds.
foreach(variant IN LISTS KVASIR_VARIANTS)
    add_custom_target(all_${variant})
endforeach()
function(psu302_main name)
    cmake_parse_arguments(ARG "" "STACK;LINKER_FILE" "SOURCES" ${ARGN})
    if(NOT ARG_STACK)
        set(ARG_STACK 4k)
    endif()
    set(_linker)
    if(ARG_LINKER_FILE)
        set(_linker LINKER_FILE ${ARG_LINKER_FILE})
    endif()
    kvasir_executable_variants(
        ${name}
        SOURCES
        ${ARG_SOURCES}
        MIN_STACK_SIZE
        ${ARG_STACK}
        OPTIMIZATION
        size
        ${_linker}
        LIBRARIES
        kvasir::devices)
    add_custom_target(${name})
    foreach(variant IN LISTS KVASIR_VARIANTS)
        target_include_directories(${name}_${variant} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src)
        add_dependencies(${name} ${name}_${variant})
        add_dependencies(all_${variant} ${name}_${variant})
    endforeach()
endfunction()

# The firmware itself, with its own linker script: flash sector 11 is the calibration store.
psu302_main(
    psu302
    SOURCES
    src/main.cpp
    STACK
    8k
    LINKER_FILE
    linker/app.ld)

# One main per example (examples/NN_name/main.cpp: one chip feature each, with a README).
psu302_main(blink SOURCES examples/01_blink/main.cpp)
psu302_main(timer_tick SOURCES examples/02_timer_tick/main.cpp)
psu302_main(fan SOURCES examples/03_fan/main.cpp)
psu302_main(usart_echo SOURCES examples/04_usart_echo/main.cpp)
psu302_main(spi_adc SOURCES examples/05_spi_adc/main.cpp)
psu302_main(i2c_temp SOURCES examples/06_i2c_temp/main.cpp)
psu302_main(adc_vin SOURCES examples/07_adc_vin/main.cpp)
psu302_main(watchdog SOURCES examples/08_watchdog/main.cpp)
psu302_main(can SOURCES examples/09_can/main.cpp)
psu302_main(boot_guard SOURCES examples/10_boot_guard/main.cpp)
psu302_main(resources SOURCES examples/11_resources/main.cpp)
psu302_main(flash SOURCES examples/12_flash/main.cpp LINKER_FILE examples/12_flash/flash.ld)
psu302_main(health_watchdog SOURCES examples/13_health_watchdog/main.cpp)
psu302_main(fault_inject SOURCES examples/14_fault_inject/main.cpp)
psu302_main(serial_number SOURCES examples/15_serial_number/main.cpp)
