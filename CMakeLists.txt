cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
project(NetPeek VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()

# Core library (network adapter inspection, formatting, portable traffic ledger)
add_library(netpeek_core STATIC
    src/format_utils.h
    src/format_utils.cpp
    src/net_info.h
    src/net_info.cpp
    src/traffic_store.h
    src/traffic_store.cpp
)

target_include_directories(netpeek_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(netpeek_core PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
)
target_link_libraries(netpeek_core PUBLIC
    iphlpapi
    ws2_32
)

if(MSVC)
    target_compile_options(netpeek_core PUBLIC /utf-8 /W4 /permissive-)
endif()

# Main GUI tray executable
add_executable(NetPeek WIN32
    src/main.cpp
    src/theme.h
    src/theme.cpp
    src/flyout_window.h
    src/flyout_window.cpp
    src/tray_app.h
    src/tray_app.cpp
    resources/NetPeek.rc
)

target_link_libraries(NetPeek PRIVATE
    netpeek_core
    user32
    gdi32
    shell32
    dwmapi
    d2d1
    dwrite
    advapi32
    uxtheme
)

if(MSVC)
    # Manifest is embedded via resources/NetPeek.rc
    target_link_options(NetPeek PRIVATE /MANIFEST:NO)
endif()

# Automated unit tests
enable_testing()

add_executable(netpeek_tests
    tests/core_tests.cpp
)
target_link_libraries(netpeek_tests PRIVATE netpeek_core)

add_test(NAME netpeek_core_tests COMMAND netpeek_tests)
