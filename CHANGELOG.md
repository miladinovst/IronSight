# Changelog

All notable changes to IronSight are documented in this file.

## [1.1.0] - 2026-11-28

### Added
- **Full Native Linux Support (`x86_64` & `ARM64`, Zero External Dependencies)**:
  - C17 Linux low-level hardware & security layer (`src/platform/linux/hw_lowlevel_linux.c`): CPUID + sysfs cache/NUMA topology, `/sys/class/dmi/id` SMBIOS, UEFI/Secure Boot/TPM 2.0 detection, monotonic/wall clocks, IEEE CRC32, and FIPS 180-4 SHA-256.
  - Real Linux telemetry providers (`src/platform/linux/providers_linux.cpp`): `/proc/stat` + `cpufreq` + `/sys/class/hwmon` (real CPU & chassis temperatures + fan RPMs without root!), dynamic `libnvidia-ml.so.1` + Linux DRM sysfs (`amdgpu`/`i915`/`xe`), `/proc/meminfo`, `/sys/block` + `/proc/diskstats` + `statvfs`, `/sys/class/power_supply` battery, `getifaddrs` + `/proc/net/dev` network, and `/proc/<pid>` process monitor.
  - Cross-platform POSIX support for `.ists` binary TSDB, BSD-socket Prometheus/JSON server, `dlopen` C ABI v1 plugin loader (`libsample_plugin.so`), native CPU/Memory/Storage benchmarks, and `ironsight-cli watch` live terminal monitor.
  - Linux `build.sh`, `installer/unix/install.sh`, `uninstall.sh`, `.deb` CPack packaging, and multi-OS GitHub Actions CI (`gcc` + `clang` on `ubuntu-latest` + MSVC on `windows-latest`) and Release workflows.

## [1.0.0] - 2026-11-28

### Added
- **C17 Low-Level Hardware & Security Engine**: CPUID brand/codename/ISA/cache/hybrid/CCD topology decoder, raw SMBIOS Type 0/1/2/3/4/17 parser with JEDEC vendor decoding, UEFI/Secure Boot/TPM 2.0/VBS/HVCI checks, and Windows CNG SHA-256.
- **Real-Time Multi-Subsystem Monitoring**:
  - CPU per-thread utilization (`NtQuerySystemInformation`), core & turbo boost clocks (`CallNtPowerInformation` + PDH), ACPI thermal zones.
  - Multi-GPU DXGI + dynamic `nvml.dll` + universal Windows PDH GPU Engine & Adapter Memory monitoring.
  - Memory allocation, commit, standby cache, pressure index, and SMBIOS Type 17 DIMM inventory.
  - Physical storage enumeration, NVMe SMART Health Log Page `0x02` (temp, wear %, spare %, TBW/TBR, POH, power cycles, media errors), mounted volumes, and live PDH throughput/latency/IOPS.
  - SetupAPI hierarchical Hardware Explorer and Display EDID discovery.
  - Laptop battery health, wear, cycle count, and charge/discharge rate (automatically hidden on desktops).
  - Network adapter IP/MAC/DNS/link speed, live Mbps, Wi-Fi SSID/signal, active TCP connections by PID, and opt-in Ping/DNS latency & jitter diagnostics.
  - Lightweight Process Monitor with CPU%, working set, private bytes, disk I/O, Authenticode signature verification, and critical-process-safe termination.
  - Anti-cheat-safe DWM frame-time / FPS / 1% & 0.1% Low / stutter analytics, session recording, and draggable transparent HUD overlay.
- **Native C/C++ Benchmarking Engine**: Single-core & multi-core ARX + AVX2/SSE2 SIMD, STREAM memory bandwidth & pointer-chase L1/RAM latency, uncached `NO_BUFFERING` temp-file storage Seq & 4K Random I/O, and Direct3D 11 Compute Shader FP32 GFLOPS.
- **Local Analytics, TSDB & Alerting**: CRC32-verified `.ists` binary time-series storage with partial-write recovery, 7-day Windows Event Log WHEA/TDR/Kernel-Power diagnostics, Welford/EMA local intelligence, hysteresis/cooldown alert rules, and HTML/JSON/CSV report export with serial redaction.
- **Classic Native Win32 Desktop UI**: Clean HWiNFO/OpenRAR-inspired interface using native `SysTreeView32`, `SysListView32`, 9-button GDI+ vector toolbar, 5-pane status bar, instant filter bar, right-click copy/process menus, native Save File dialogs, system tray integration, and WIC PNG screenshot capture (`--screenshot`).
- **Engine Self-Instrumentation**: Per-provider microsecond poll profiling (`ironsight-cli profile`), fault counters, and steady-state immutable index map reuse.
- **Extensibility & Optional Remote Metrics**: Versioned C ABI v1 native plugin architecture (`sample_plugin.dll`) and disabled-by-default localhost Prometheus `/metrics` & JSON server.
