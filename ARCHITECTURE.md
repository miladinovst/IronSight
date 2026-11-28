# IronSight Architecture

## 1. Layered System Design

IronSight separates low-level hardware interrogation, telemetry aggregation, local analytics, persistence, and native GPU-accelerated presentation into four clear layers:

1. **C17 Low-Level Hardware & Security Layer (`src/hardware/hw_lowlevel.c`, `src/security/security_info.c`)**
   - Pure C17 translation units with zero C++ runtime overhead.
   - Executes x86-64 `__cpuid` / `__cpuidex` feature, topology, and cache queries.
   - Parses raw SMBIOS firmware tables via `GetSystemFirmwareTable('RSMB', 0, ...)` without elevation.
   - Reads UEFI boot mode, Secure Boot, TPM 2.0/1.2 (`tbs.dll`), VBS/HVCI, and Windows CNG SHA-256 (`bcrypt.dll`).
2. **Hardware Telemetry Providers (`src/cpu`, `gpu`, `memory`, `storage`, `motherboard`, `battery`, `network`, `processes`, `gaming`)**
   - Each provider implements `ISensorProvider` and is fault-isolated inside `SensorEngine::poll_once()`.
   - Optional vendor libraries (`nvml.dll`, `wlanapi.dll`, `wevtapi.dll`, `tbs.dll`, `d3d11.dll`, `d3dcompiler_47.dll`) are dynamically loaded with safe search flags (`LOAD_LIBRARY_SEARCH_SYSTEM32`) so missing DLLs never prevent startup.
3. **Core Engine & Local Analytics (`src/sensors`, `history`, `diagnostics`, `intelligence`, `alerts`, `benchmarks`, `remote`, `plugins`, `core`)**
   - `SensorEngine` maintains per-sensor 300-sample ring buffers, running min/max/avg statistics, stale-measurement detection, and publishes immutable `std::shared_ptr<const SensorSnapshot>` objects so the UI thread never blocks on hardware I/O.
   - `TimeSeriesStore` writes CRC32-verified 24-byte binary records to `.ists` files with automatic partial-write recovery and bounded retention compaction.
   - `DiagnosticsEngine` and `IntelligenceEngine` evaluate thermal/power/SMART/memory/PCIe/event-log findings and online Welford/EMA/slope baselines strictly offline.
4. **Classic Native Win32 Desktop UI (`src/ui`, `src/app`)**
   - Uses true native Windows Common Controls (`ComCtl32 v6`: `SysTreeView32`, `SysListView32`, `msctls_statusbar32`, `msctls_progress32`) plus a crisp double-buffered GDI+ vector icon toolbar, WIC PNG screenshot export, and a zero-injection transparent HUD overlay.
   - Updates ListView cells in-place (`LVS_EX_DOUBLEBUFFER` + diffed `ListView_SetItemText`) so scroll position and selection never jump during live 1 Hz refreshes.
   - Skips UI refreshes while minimized (`IsIconic`) and automatically switches `SensorEngine` to low-power adaptive polling.

## 2. Concurrency & Ownership Model

- **UI Thread**: Exclusively owns Win32 `HWND` controls and input state. Never executes hardware IOCTLs, PDH queries, or disk flushes; reads only immutable snapshots (with shared topology index maps for zero steady-state hash-map allocations) and shallow copies of `FullSystemState`.
- **Sensor Polling Thread**: Single dedicated background thread inside `SensorEngine` running on a monotonic `QueryPerformanceCounter` schedule.
- **Benchmark Thread**: Single cancellable worker thread in `BenchmarkEngine`; CPU/Memory multi-threaded benchmarks spawn scoped `std::thread` pools joined before completion.
- **Remote Server Thread (Optional)**: Spawned only when explicitly enabled by the user; uses `select()` with bounded socket timeouts and constant-time bearer token verification.

## 3. Future Cross-Platform Abstraction Strategy

Public interfaces in `include/ironsight/` (`types.h`, `hw_lowlevel.h`, `sensor.hpp`, `hardware_state.hpp`, `plugin_api.h`) contain zero Win32 header includes. Platform-specific implementations live strictly inside `src/`, enabling future Linux (`/sys/class/hwmon`, `/proc`, DRM/NVML) and Windows ARM64 backends without compromising native Windows x64 performance.
