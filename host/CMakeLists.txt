# psu302ctl: the host end of app/Protocol.hpp - over the DEBUG header's UART (a serial device) or over the probe
# (uc_log_printer's duplex socket, <build>/rtt_log/<target>/duplex.0.sock).
#
# cmake -S host -B build/host -G Ninja && cmake --build build/host build/host/psu302ctl /dev/ttyUSB0 status
# build/host/psu302ctl build/rtt_log/psu302_release_log/duplex.0.sock set 12.0 0.5 on
cmake_minimum_required(VERSION 3.28)

project(psu302_host LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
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

add_executable(psu302ctl psu302ctl.cpp)
target_include_directories(psu302ctl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(psu302ctl PRIVATE aglio::aglio)
target_compile_options(psu302ctl PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
