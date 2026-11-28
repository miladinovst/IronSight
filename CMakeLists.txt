cmake_minimum_required(VERSION 3.22)
project(IronSight VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT in Release for standalone portable zero-dependency executable
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)

# Common compiler & security hardening flags
function(ironsight_apply_hardening target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4
            /permissive-
            /utf-8
            /GS
            /sdl
            /guard:cf
            $<$<CONFIG:Release>:/O2 /GL>
        )
        target_link_options(${target_name} PRIVATE
            /DYNAMICBASE
            /NXCOMPAT
            /HIGHENTROPYVA
            /GUARD:CF
            $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
        )
        target_compile_definitions(${target_name} PRIVATE
            UNICODE
            _UNICODE
            NOMINMAX
        )
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_definitions(${target_name} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 1. Core Hardware, Sensor, Storage, Diagnostics, Benchmark & Engine Library
# ---------------------------------------------------------------------------
add_library(ironsight_core STATIC
    src/hardware/hw_lowlevel.c
    src/security/security_info.c
    src/sensors/sensor_engine.cpp
    src/configuration/config.cpp
    src/cpu/cpu_monitor.cpp
    src/gpu/gpu_monitor.cpp
    src/memory/memory_monitor.cpp
    src/storage/storage_monitor.cpp
    src/motherboard/motherboard_monitor.cpp
    src/battery/battery_monitor.cpp
    src/network/network_monitor.cpp
    src/processes/process_monitor.cpp
    src/gaming/gaming_monitor.cpp
    src/benchmarks/benchmark_engine.cpp
    src/history/tsdb.cpp
    src/diagnostics/diagnostics_engine.cpp
    src/intelligence/intelligence_engine.cpp
    src/alerts/alert_engine.cpp
    src/remote/remote_server.cpp
    src/plugins/plugin_manager.cpp
    src/core/coordinator.cpp
)

target_include_directories(ironsight_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(ironsight_core PUBLIC
    dxgi
    pdh
    powrprof
    psapi
    setupapi
    cfgmgr32
    iphlpapi
    ws2_32
    bcrypt
    wintrust
    dwmapi
    shell32
    advapi32
)
ironsight_apply_hardening(ironsight_core)

# ---------------------------------------------------------------------------
# 2. Classic Native Win32 Desktop GUI (IronSight.exe)
# ---------------------------------------------------------------------------
add_executable(IronSight WIN32
    src/app/main_gui.cpp
    src/ui/classic_toolbar.cpp
    src/ui/classic_window.cpp
    src/ui/overlay_window.cpp
    assets/ironsight.rc
    assets/ironsight.manifest
)

target_link_libraries(IronSight PRIVATE
    ironsight_core
    comctl32
    comdlg32
    gdiplus
    uxtheme
    dwmapi
    shell32
    ole32
    windowscodecs
)
ironsight_apply_hardening(IronSight)

# ---------------------------------------------------------------------------
# 3. Portable Command-Line Interface & Headless Exporter (ironsight-cli.exe)
# ---------------------------------------------------------------------------
add_executable(ironsight-cli
    src/cli/main_cli.cpp
)
target_link_libraries(ironsight-cli PRIVATE ironsight_core)
ironsight_apply_hardening(ironsight-cli)

# ---------------------------------------------------------------------------
# 4. Reference Sample Plugin DLL (Versioned C ABI v1)
# ---------------------------------------------------------------------------
add_library(sample_plugin SHARED
    plugins/sample_plugin/sample_plugin.c
)
target_include_directories(sample_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
ironsight_apply_hardening(sample_plugin)

# ---------------------------------------------------------------------------
# 5. Lightweight Automated Verification Suite (ironsight_tests.exe)
# ---------------------------------------------------------------------------
add_executable(ironsight_tests
    tests/ironsight_tests.cpp
)
target_link_libraries(ironsight_tests PRIVATE ironsight_core)
add_dependencies(ironsight_tests sample_plugin)
ironsight_apply_hardening(ironsight_tests)

add_test(NAME ironsight_full_suite COMMAND ironsight_tests)
