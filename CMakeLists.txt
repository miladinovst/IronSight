cmake_minimum_required(VERSION 3.22)
project(IronSight VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)

function(ironsight_apply_hardening target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4 /permissive- /utf-8 /GS /sdl /guard:cf
            $<$<CONFIG:Release>:/O2 /GL>
        )
        target_link_options(${target_name} PRIVATE
            /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /GUARD:CF
            $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
        )
        target_compile_definitions(${target_name} PRIVATE UNICODE _UNICODE NOMINMAX)
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall -Wextra -Wpedantic
            $<$<CONFIG:Release>:-O2 -fstack-protector-strong>
        )
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 1. Core Hardware, Sensor, Storage, Diagnostics, Benchmark & Engine Library
# ---------------------------------------------------------------------------
set(IRONSIGHT_COMMON_SOURCES
    src/sensors/sensor_engine.cpp
    src/configuration/config.cpp
    src/benchmarks/benchmark_engine.cpp
    src/history/tsdb.cpp
    src/diagnostics/diagnostics_engine.cpp
    src/intelligence/intelligence_engine.cpp
    src/alerts/alert_engine.cpp
    src/remote/remote_server.cpp
    src/plugins/plugin_manager.cpp
    src/core/coordinator.cpp
)

if(WIN32)
    set(IRONSIGHT_PLATFORM_SOURCES
        src/hardware/hw_lowlevel.c
        src/security/security_info.c
        src/cpu/cpu_monitor.cpp
        src/gpu/gpu_monitor.cpp
        src/memory/memory_monitor.cpp
        src/storage/storage_monitor.cpp
        src/motherboard/motherboard_monitor.cpp
        src/battery/battery_monitor.cpp
        src/network/network_monitor.cpp
        src/processes/process_monitor.cpp
        src/gaming/gaming_monitor.cpp
    )
elseif(UNIX AND NOT APPLE)
    set(IRONSIGHT_PLATFORM_SOURCES
        src/platform/linux/hw_lowlevel_linux.c
        src/platform/linux/providers_linux.cpp
    )
else()
    message(FATAL_ERROR "Unsupported platform: IronSight currently supports Windows and Linux.")
endif()

add_library(ironsight_core STATIC
    ${IRONSIGHT_COMMON_SOURCES}
    ${IRONSIGHT_PLATFORM_SOURCES}
)

target_include_directories(ironsight_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(WIN32)
    target_link_libraries(ironsight_core PUBLIC
        dxgi pdh powrprof psapi setupapi cfgmgr32
        iphlpapi ws2_32 bcrypt wintrust dwmapi shell32 advapi32
    )
else()
    find_package(Threads REQUIRED)
    target_link_libraries(ironsight_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endif()
ironsight_apply_hardening(ironsight_core)

# ---------------------------------------------------------------------------
# 2. Classic Native Win32 Desktop GUI (Windows: IronSight.exe)
# ---------------------------------------------------------------------------
if(WIN32)
    add_executable(IronSight WIN32
        src/app/main_gui.cpp
        src/ui/classic_toolbar.cpp
        src/ui/classic_window.cpp
        src/ui/overlay_window.cpp
        assets/ironsight.rc
        assets/ironsight.manifest
    )
    target_link_libraries(IronSight PRIVATE
        ironsight_core comctl32 comdlg32 gdiplus uxtheme dwmapi shell32 ole32 windowscodecs
    )
    ironsight_apply_hardening(IronSight)
endif()

# ---------------------------------------------------------------------------
# 3. Cross-Platform CLI, Live Terminal Monitor & Exporter (ironsight-cli)
# ---------------------------------------------------------------------------
add_executable(ironsight-cli src/cli/main_cli.cpp)
target_link_libraries(ironsight-cli PRIVATE ironsight_core)
ironsight_apply_hardening(ironsight-cli)

# ---------------------------------------------------------------------------
# 4. Reference Sample Plugin (Versioned C ABI v1: .dll / .so)
# ---------------------------------------------------------------------------
add_library(sample_plugin SHARED plugins/sample_plugin/sample_plugin.c)
target_include_directories(sample_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
ironsight_apply_hardening(sample_plugin)

# ---------------------------------------------------------------------------
# 5. Automated 10-Suite Verification Harness (ironsight_tests)
# ---------------------------------------------------------------------------
add_executable(ironsight_tests tests/ironsight_tests.cpp)
target_link_libraries(ironsight_tests PRIVATE ironsight_core)
add_dependencies(ironsight_tests sample_plugin)
ironsight_apply_hardening(ironsight_tests)

add_test(NAME ironsight_full_suite COMMAND ironsight_tests)

# Install & CPack (.deb on Linux)
install(TARGETS ironsight-cli RUNTIME DESTINATION bin)
if(WIN32)
    install(TARGETS IronSight RUNTIME DESTINATION bin)
endif()

set(CPACK_PACKAGE_NAME "ironsight")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_VENDOR "IronSight Open-Source Contributors")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native zero-dependency C17/C++23 hardware monitor, diagnostics & benchmark suite")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Stefan Miladinovic <stefanmiladinovic@digitalbricks.ai>")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
include(CPack)
