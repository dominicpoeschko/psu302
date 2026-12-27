# The host tests of psu302's application logic (src/app/): dither pattern, scaling and calibration, fan curve, relay
# sequencing, the calibration record, the protocol. They build from a lone checkout - aglio comes from the sibling
# checkout in kvasir_work when there is one, else from GitHub.
#
# * clang: cmake -S tests -B build/tests-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++
# * gcc:   cmake -S tests -B build/tests-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++
# * then:  cmake --build build/tests-<c> && ctest --test-dir build/tests-<c> --output-on-failure
cmake_minimum_required(VERSION 3.28)

project(psu302_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# No build type is CI's build (.github/workflows/ci.yml): Release with its asserts, -O3 without NDEBUG - the firmware
# keeps its assert()s too.
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE
        Release
        CACHE STRING "" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE
        -O3
        CACHE STRING "" FORCE)
endif()

include(FetchContent)
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_AGLIO AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../../aglio/CMakeLists.txt)
    set(FETCHCONTENT_SOURCE_DIR_AGLIO ${CMAKE_CURRENT_SOURCE_DIR}/../../aglio)
endif()
# Without enchantum (enum names in aglio's printing, not needed here) one dependency less to fetch.
set(AGLIO_USE_ENCHANTUM
    OFF
    CACHE BOOL "" FORCE)
FetchContent_Declare(
    aglio
    GIT_REPOSITORY https://github.com/dominicpoeschko/aglio.git
    GIT_TAG master
    SYSTEM)
FetchContent_MakeAvailable(aglio)

# mp-units for app/Controller.hpp's readings: the firmware's version (v2.5.0, which kvasir_devices brings there), its
# headers only (no contract library, no C++ modules), always fetched into this tree's own _deps. SYSTEM: the warnings
# apply to our code, not to the library.
set(MP_UNITS_API_CONTRACTS
    "NONE"
    CACHE STRING "")
set(MP_UNITS_BUILD_CXX_MODULES
    OFF
    CACHE BOOL "")
set(MP_UNITS_BUILD_INSTALL
    OFF
    CACHE BOOL "")
FetchContent_Declare(
    mp-units
    GIT_REPOSITORY https://github.com/mpusz/mp-units.git
    GIT_TAG v2.5.0
    GIT_SHALLOW ON
    SYSTEM SOURCE_SUBDIR src)
FetchContent_MakeAvailable(mp-units)

enable_testing()

# The firmware's language flags (no exceptions, no RTTI) and warning set: clang -Weverything with ASan/UBSan (-g: the
# reports name file and line), gcc -Wall -Wextra -Wconversion.
function(psu302_test name)
    add_executable(${name} ${name}.cpp)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
    target_link_libraries(${name} PRIVATE aglio::aglio)
    target_compile_options(${name} PRIVATE -fno-exceptions -fno-rtti)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(
            ${name}
            PRIVATE -Weverything
                    -Wno-c++98-compat
                    -Wno-c++98-compat-pedantic
                    -Wno-c++20-compat
                    -Wno-pre-c2x-compat
                    -Wno-padded
                    -Wno-switch-default
                    -Wno-covered-switch-default
                    -Wno-unsafe-buffer-usage
                    -Wno-exit-time-destructors
                    -Wno-global-constructors
                    -Wno-unknown-warning-option
                    -Wno-nrvo
                    -Wno-lifetime-safety-intra-tu-suggestions
                    -Wno-lifetime-safety-intra-tu-constructor-suggestions
                    -fsanitize=address,undefined
                    -fno-sanitize-recover=all
                    -fno-omit-frame-pointer
                    -g)
        target_link_options(${name} PRIVATE -fsanitize=address,undefined)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -pedantic -Wconversion -Wsign-conversion)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
endfunction()

psu302_test(dither_test)
psu302_test(scaling_test)
psu302_test(fan_curve_test)
psu302_test(relay_test)
psu302_test(setpoint_ramp_test)
psu302_test(cal_record_test)
psu302_test(protocol_test)
psu302_test(controller_test)
target_link_libraries(controller_test PRIVATE mp-units::systems)
# psu302_tui's model (tui/Model.hpp) and the host's frame reader (host/Frames.hpp): no RTXUI, no sockets.
psu302_test(tui_model_test)
target_include_directories(tui_model_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../host
                                                  ${CMAKE_CURRENT_SOURCE_DIR}/../tui)
