# psu302_tui: the channel's remote control in a terminal (RTXUI: HTML templates and CSS), a host program built on its
# own (`just tui`), not part of the firmware build. It talks app/Protocol.hpp to the socket uc_log_printer opens for the
# firmware's "control" duplex channel, or to the DEBUG header's UART; host/Frames.hpp and host/Transport.hpp are
# psu302ctl's.
#
# psu302_fake is the board for testing it without one: the firmware's App::Controller behind a unix socket. The
# end-to-end test (e2e_test.sh) runs psu302_tui --dump against it, and --render (the screen headless, driven by keys and
# clicks): ctest --test-dir build_tui.
#
# cmake -S tui -B build_tui -G Ninja && cmake --build build_tui && ctest --test-dir build_tui --output-on-failure
cmake_minimum_required(VERSION 3.28)

project(psu302_tui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# No build type is CI's build (.github/workflows/ci.yml): Release with its asserts, -O3 without NDEBUG.
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE
        Release
        CACHE STRING "" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE
        -O3
        CACHE STRING "" FORCE)
endif()

include(FetchContent)

# aglio: the sibling checkout if it is there, as host/ and tests/ take it; its own CMake brings glaze.
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_AGLIO AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../../aglio/CMakeLists.txt)
    set(FETCHCONTENT_SOURCE_DIR_AGLIO ${CMAKE_CURRENT_SOURCE_DIR}/../../aglio)
endif()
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

# RTXUI, the version uc_log_printer's window uses, always fetched into this tree's own _deps: no find_package, and never
# another tree's copy.
FetchContent_Declare(
    rtxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/RTXUI
    GIT_TAG v0.1.5
    SYSTEM)
FetchContent_MakeAvailable(rtxui)
# RTXUI's own sources, not ours: no warnings, and optimised in a Debug tree too (RTXUI picks Release only for an empty
# build type; at -O0 a frame costs ten times as much). v0.1.5 has one library target, `rtxui`. It dynamic_casts its
# components and terminal device: psu302_tui keeps the default RTTI (no -fno-rtti here).
target_compile_options(rtxui PRIVATE -w $<$<CONFIG:Debug>:-O2>)
set_target_properties(rtxui PROPERTIES COMPILE_WARNING_AS_ERROR OFF)

set(PSU302_HOST_WARNINGS -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow)

add_executable(psu302_tui main.cpp)
target_include_directories(psu302_tui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../host
                                              ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(psu302_tui PRIVATE aglio::aglio rtxui)
# Where `just log` puts the printer's unix sockets: the tui looks there for psu302_*/duplex.0.sock when not told
# otherwise ($PSU302_RTT_LOG_DIR overrides it).
cmake_path(SET PSU302_RTT_LOG_DIR NORMALIZE "${CMAKE_CURRENT_SOURCE_DIR}/../build/rtt_log")
target_compile_definitions(psu302_tui PRIVATE TUI_RTT_LOG_DIR="${PSU302_RTT_LOG_DIR}")
target_compile_options(psu302_tui PRIVATE ${PSU302_HOST_WARNINGS})

add_executable(psu302_fake fake_psu.cpp)
target_include_directories(psu302_fake PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../host ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(psu302_fake PRIVATE aglio::aglio mp-units::systems)
target_compile_options(psu302_fake PRIVATE ${PSU302_HOST_WARNINGS})

enable_testing()
add_test(NAME tui_e2e COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/e2e_test.sh $<TARGET_FILE:psu302_fake>
                              $<TARGET_FILE:psu302_tui> ${CMAKE_CURRENT_BINARY_DIR}/e2e)
set_tests_properties(tui_e2e PROPERTIES TIMEOUT 120)
