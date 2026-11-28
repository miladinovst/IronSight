<p align="center">
  <img src="assets/ironsight.svg" alt="IronSight Logo" width="96"/>
</p>

<h1 align="center">IronSight</h1>

<p align="center">
  Ultra-lightweight, zero-dependency, native C17 / C++23 hardware monitor, diagnostics suite, and benchmarking engine for Windows and Linux.
  <br/>
  <a href="https://miladinovst.github.io/IronSight/"><strong>Project Website</strong></a> &middot;
  <a href="https://github.com/miladinovst/IronSight/releases/latest"><strong>Download v1.1.0</strong></a> &middot;
  <a href="https://github.com/miladinovst/IronSight/issues"><strong>Report Bug</strong></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C17%20%2B%20C%2B%2B23-Native-2563EB?style=flat-square" alt="C17 + C++23"/>
  <img src="https://img.shields.io/badge/Platform-Windows%20%7C%20Linux-18181B?style=flat-square" alt="Windows and Linux"/>
  <img src="https://img.shields.io/badge/Portable%20Binary-892%20KB-16A34A?style=flat-square" alt="892 KB Portable"/>
  <img src="https://img.shields.io/badge/Dependencies-Zero-10B981?style=flat-square" alt="Zero Dependencies"/>
  <img src="https://img.shields.io/badge/License-MIT-F59E0B?style=flat-square" alt="MIT License"/>
</p>

<p align="center">
  <img src="assets/screenshot.png" alt="IronSight Classic Native Win32 Hardware Summary Screenshot" width="840"/>
</p>

<p align="center">
  <img src="assets/screenshot_sensors.png" alt="IronSight Classic Sensors Spreadsheet Screenshot" width="840"/>
</p>

---

## Overview

**IronSight** is a fast, stupid-simple, production-grade open-source native Windows hardware monitoring, diagnostics, and benchmarking utility built purely in **C17 and C++23** with **zero mandatory third-party runtime dependencies**.

Designed in the timeless, no-nonsense tradition of classic Windows utilities (**HWiNFO64, CPU-Z, CrystalDiskInfo, WinRAR, and Process Explorer**), IronSight uses real native Win32 Common Controls (`SysTreeView32`, `SysListView32`, classic menu bar, 9-button GDI+ icon toolbar, and 5-pane status bar) instead of bloated modern web/dark-card frameworks. Everything fits into a single **892 KB portable executable** running at **0.11% CPU** with zero telemetry, zero ads, and no mandatory administrator privileges.

It ships as four clean CMake targets:
- **`ironsight_core`**: Modular static C17/C++23 library (CPUID, raw SMBIOS, DXGI, NVML, PDH, Storage/NVMe SMART, IP Helper, TSDB, Diagnostics, Benchmarks, Alerts, Remote Server, Plugin Loader).
- **`IronSight.exe`**: Classic native **Win32 + ComCtl32 + GDI+** desktop GUI (**892 KB** standalone static-CRT binary).
- **`ironsight-cli.exe`**: Fast headless CLI for system summaries, sensor dumps, benchmarks, HTML/JSON/CSV exports, and Prometheus scraping (**757 KB**).
- **`sample_plugin.dll`**: Reference native plugin demonstrating the versioned C ABI v1 extensibility interface.

---

## Measured Footprint & Real-Hardware Benchmarks

Measured on **Windows 11 Pro 25H2 (Build 26200)**, **AMD Ryzen 9 5900X (12C/24T)**, **NVIDIA GeForce RTX 3060 Ti**, **64 GB DDR4**, **Crucial P3 Plus 2 TB NVMe**:

| Metric | Measured Value | Notes |
| :--- | :---: | :--- |
| **Portable GUI Executable (`IronSight.exe`)** | **892.5 KB** | Static CRT (`/MT`), zero VC++ Redistributable required |
| **Portable CLI Executable (`ironsight-cli.exe`)** | **757 KB** | Headless summaries, benchmarks, exports & Prometheus |
| **Active GUI Steady-State CPU Usage** | **0.11%** | Polling 70 live sensors + live native Win32 tables |
| **Active GUI Private Memory** | **37.3 MB** | Zero Chromium/Direct2D swapchain bloat |
| **CPU Single / Multi-Core Benchmark** | **82,779 / 1,248,995 pts** | 64-bit ARX Integer + AVX2 FMA3 SIMD (`15.1x` scaling) |
| **Memory Cache / RAM Latency** | **1.05 ns L1 / 62.4 ns RAM** | Pointer-chase latency + 19.6 GB/s STREAM Triad |
| **Uncached Storage Benchmark (`NO_BUFFERING`)** | **2,163 MB/s R / 1,595 MB/s W** | 128 MB auto-deleted temp file + 11,963 4K Random IOPS |
| **GPU DirectCompute FP32 Benchmark** | **12,715.6 GFLOPS** | Direct3D 11 `cs_5_0` FP32 FMA shader on RTX 3060 Ti |

---

## Subsystem Coverage

| Subsystem | Data Sources | Key Metrics | Provenance Transparency |
| :--- | :--- | :--- | :--- |
| **Processor** | CPUID (`__cpuidex`), `NtQuerySystemInformation`, `CallNtPowerInformation`, PDH, SMBIOS Type 4 | Architecture, codename, node, ISA flags (AVX2/AVX-512/FMA3/AES-NI/SVM/VMX), L1/L2/L3 caches, hybrid P/E & CCD/NUMA topology, per-thread load & boost MHz | Direct die MSR/RAPL marked `Privileged Req` without signed driver |
| **Graphics** | DXGI 1.6, Dynamic `nvml.dll` (NVIDIA), PDH GPU Engine & Adapter Memory | Multi-GPU support, core/mem clocks, temp, slowdown limit, fan %, board power & limit, VRAM/shared usage, PCIe gen/width/TX/RX, 3D/Copy/Enc/Dec engines, throttle reasons | Zero proprietary SDKs bundled; dynamically loaded when installed |
| **Memory** | `GlobalMemoryStatusEx`, `GetPerformanceInfo`, PDH, SMBIOS Type 17 | Physical/available/commit/standby/kernel usage, pressure index, per-DIMM DDR gen, MT/s, JEDEC manufacturer, part number, voltage, ECC status | 100% real firmware & OS counters |
| **Storage & SMART** | `IOCTL_STORAGE_QUERY_PROPERTY`, NVMe Log Page `0x02`, PDH PhysicalDisk | Model, firmware, serial, NVMe/SATA/USB detection, drive temperature, endurance %, available spare, TBW/TBR, power-on hours, power cycles, unsafe shutdowns, media errors, live MB/s, latency & IOPS | Never fabricates exact drive failure dates |
| **Motherboard & Security** | Raw SMBIOS (`GetSystemFirmwareTable('RSMB')`), `GetFirmwareType`, `tbs.dll`, SetupAPI, EDID | Baseboard, BIOS version/date, UEFI, Secure Boot, TPM 2.0/1.2, VBS/HVCI, ACPI thermal zones, hierarchical PCIe/USB/Audio/Monitor EDID explorer | Unsafe EC/Super I/O port polling disabled by design |
| **Battery (Laptops)** | `GetSystemPowerStatus`, `IOCTL_BATTERY_QUERY_*` | Design vs full-charge mWh, wear %, cycle count, charge/discharge mW, voltage, estimated runtime | Battery page automatically hidden on desktops |
| **Network** | IP Helper (`GetAdaptersAddresses`, `GetIfTable2`, `GetExtendedTcpTable`), `wlanapi.dll`, `IcmpSendEcho` | Real-time Mbps down/up, total RX/TX, link speed, IPv4/IPv6/MAC/DNS, Wi-Fi SSID & signal, packet errors, active TCP connections by PID | External Ping/DNS tests strictly opt-in (offline by default) |
| **Processes** | Toolhelp32, `GetProcessMemoryInfo`, `GetProcessIoCounters`, `WinVerifyTrust` | Live sortable/searchable Task Manager with CPU%, Working Set, Private bytes, Disk KB/s, threads, handles, Authenticode signature, safe Terminate | Critical Windows system processes strictly protected |
| **Gaming & HUD** | `DwmGetCompositionTimingInfo` (Zero-Injection) | Live FPS, Avg/Min/Max, 1% Low, 0.1% Low, P95/P99 frame-time, stutter spikes, FPS/Watt, session recorder, draggable transparent HUD overlay | Zero DLL injection; 100% anti-cheat safe |
| **Storage, Diagnostics & Remote** | Internal `.ists` binary TSDB, `wevtapi.dll`, WinSock2, Windows CNG (`bcrypt.dll`) | CRC32-verified time-series history (1m–30d), 7-day WHEA/TDR/Kernel-Power event scan, local Welford/EMA intelligence, hysteresis alerts, HTML/JSON/CSV reports with serial redaction, opt-in localhost Prometheus `/metrics` | Disabled by default; non-localhost binds require Bearer token |

---

## Installation & Setup

### Windows
1. **Portable ZIP or Setup Wizard**: Download `IronSight-1.0.0-win64.zip` or `IronSight-Setup-1.0.0-win64.exe` from GitHub Releases.
2. **Per-User PowerShell Installer (No Admin Required)**:
   ```powershell
   # Installs to %LOCALAPPDATA%\IronSight, adds to User PATH, creates Start Menu/Desktop shortcuts,
   # and registers an Installed Apps uninstall entry
   .\installer\windows\install.ps1

   # Cleanly uninstall at any time
   .\installer\windows\uninstall.ps1
   ```
3. **Package a Local Release Bundle**:
   ```powershell
   .\scripts\package_release.ps1
   ```

---

### Linux (x86_64 & ARM64)
1. **Tarball / `.deb` Release**: Download `IronSight-1.1.0-linux-x86_64.tar.gz` or `ironsight-1.1.0-Linux.deb` from GitHub Releases.
2. **Build & Install from Source (GCC 12+ or Clang 15+)**:
   ```bash
   chmod +x build.sh installer/unix/install.sh installer/unix/uninstall.sh
   ./build.sh
   ./installer/unix/install.sh

   # Live refreshing terminal dashboard (ideal for desktops, laptops & SSH servers)
   ironsight-cli watch

   # Cleanly uninstall
   ./installer/unix/uninstall.sh
   ```
   > **Platform Note (iOS)**: Apple's iOS App Sandbox prohibits reading hardware temperatures, clocks, SMART/NVMe logs, SMBIOS, USB/PCIe inventories, and other running processes, so IronSight focuses on full native **Windows** and **Linux** support rather than shipping a crippled sandboxed stub.

### Build from Source (Windows)

### Prerequisites
- Windows 10/11 x64
- Visual Studio 2022 / Build Tools (MSVC with C17 + C++23 and Windows 10/11 SDK)
- CMake 3.22+ and Ninja (both bundled with Visual Studio)

### One-Command Build, Test & Launch
```powershell
# Configure, build (0 warnings at /W4, static CRT), run all 10 automated test suites, and launch IronSight.exe
.\build.ps1 -Test -RunGui
```

### Manual CMake
```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

---

## CLI Quick Reference

```powershell
# Full hardware, security, storage SMART, and sensor summary
ironsight-cli summary

# Dump all live sensors with Min / Max / Measurement Type / Source
ironsight-cli sensors

# Run local hardware diagnostics and 7-day Windows WHEA/TDR Event Log scan
ironsight-cli diagnostics

# Run native C/C++ + Direct3D 11 Compute benchmarks (cpu | mem | disk | gpu | all)
ironsight-cli bench all

# Export self-contained HTML, JSON, or CSV reports (optional --redact hides serial numbers)
ironsight-cli export-html report.html --redact
ironsight-cli export-json snapshot.json --redact
ironsight-cli export-csv sensors.csv

# Start optional read-only localhost Prometheus /metrics & JSON server
ironsight-cli serve 9188

# Measure per-provider poll latency (ms) and memory footprint
ironsight-cli profile

# Capture a pixel-accurate PNG screenshot directly from the native Win32 GUI
IronSight.exe --view summary --screenshot dashboard.png
```

---

## GUI Keyboard Shortcuts

| Shortcut | Action | Shortcut | Action |
| :--- | :--- | :--- | :--- |
| `F1` | Hardware Summary Tree & Properties | `F4` | Benchmarks & Gaming FPS |
| `F2` | Live Sensors Spreadsheet | `F5` | Health, Diagnostics & Alerts |
| `F3` | Processes (Task Manager) | `F6` | Force Refresh All Probes |
| `Right-Click` | Copy Value / Row / Table / End Process | `Alt+F4` | Exit IronSight |

---

## Project Structure

```text
HardWare-Monitor-OpenSource/
├── .github/
│   ├── ISSUE_TEMPLATE/        # Bug report & feature request templates
│   ├── PULL_REQUEST_TEMPLATE.md
│   └── workflows/             # ci.yml (MSVC build + tests) & release.yml
├── assets/                    # ironsight.svg, ironsight.ico, screenshot.png, manifest & rc
├── docs/                      # GitHub Pages website (index.html) + specs & compatibility matrix
│   ├── index.html             # Static project website
│   ├── STORAGE_FORMAT.md      # .ists binary time-series file specification
│   ├── COMPATIBILITY.md       # Confirmed / Partial / Privileged hardware matrix
│   ├── PLUGINS.md             # Versioned C ABI v1 plugin guide
│   └── KNOWLEDGE_GRAPH.json   # Machine-readable architecture & feature graph
├── driver/                    # Optional read-only kernel driver IOCTL contract & WDK notes
├── include/ironsight/         # Public C17 & C++23 headers + plugin_api.h
├── installer/windows/         # install.ps1, uninstall.ps1, ironsight.iss (Inno Setup 6)
├── plugins/sample_plugin/     # Reference C17 native plugin (sample_plugin.dll)
├── scripts/
│   └── package_release.ps1    # Local Windows release packager (.zip + Inno Setup + SHA256)
├── src/
│   ├── app/                   # WinMain GUI entry point
│   ├── cli/                   # Portable CLI (ironsight-cli.exe)
│   ├── core/                  # MonitorCoordinator orchestration
│   ├── hardware/              # C17 CPUID & raw SMBIOS parser + provider interfaces
│   ├── security/              # C17 UEFI/Secure Boot/TPM + Windows CNG SHA-256
│   ├── sensors/               # Thread-safe real-time sensor engine & ring buffers
│   ├── cpu/ gpu/ memory/ storage/ motherboard/ battery/ network/ processes/ gaming/
│   ├── benchmarks/            # Native CPU, STREAM Memory, Uncached Storage & D3D11 Compute
│   ├── diagnostics/ intelligence/ history/ alerts/ remote/ plugins/ configuration/
│   └── ui/                    # Classic Win32 + ComCtl32 + GDI+ GUI & HUD overlay
├── tests/                     # Automated 10-suite verification harness (ironsight_tests.exe)
├── ARCHITECTURE.md            # Layered system architecture & concurrency model
├── DEPENDENCIES.md            # Zero-dependency audit & optional vendor DLL policy
├── SECURITY.md                # Security invariants & vulnerability disclosure
├── CONTRIBUTING.md            # Contributor workflow & coding standards
├── CHANGELOG.md               # Release history
├── CMakeLists.txt             # C17 + C++23 CMake build configuration
├── build.ps1                  # One-command Windows build, test & run script
└── LICENSE                    # MIT License
```

---

## Documentation

- **System Architecture**: [ARCHITECTURE.md](ARCHITECTURE.md)
- **Dependency Inventory**: [DEPENDENCIES.md](DEPENDENCIES.md)
- **Hardware Compatibility Matrix**: [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md)
- **Binary Time-Series Format (`.ists`)**: [docs/STORAGE_FORMAT.md](docs/STORAGE_FORMAT.md)
- **Native C ABI Plugin Guide**: [docs/PLUGINS.md](docs/PLUGINS.md)
- **Optional Signed Driver Contract**: [driver/README.md](driver/README.md)
- **Security Policy**: [SECURITY.md](SECURITY.md)
- **Contributing Guide**: [CONTRIBUTING.md](CONTRIBUTING.md)

---

## License

IronSight is open-source software licensed under the **MIT License**. See [LICENSE](LICENSE) for full terms.

All third-party hardware names, trademarks, and optional runtime vendor libraries (`nvml.dll`, etc.) remain the property of their respective owners. IronSight is an independent clean-room project and does not bundle proprietary vendor binaries.
