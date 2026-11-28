# Dependency Inventory

IronSight enforces a **zero mandatory third-party dependency** architecture.

## Build-Time Tools
- **Compiler**: MSVC (Visual Studio 2022 / Build Tools 18, C17 + C++23) or Clang-CL.
- **Build System**: CMake 3.22+ and Ninja.
- **OS SDK**: Windows 10/11 SDK (tested with `10.0.26100.0`).
- **Installer (Optional)**: Inno Setup 6 (`ISCC.exe`) for building the optional Windows Setup `.exe`.

## Runtime Libraries
IronSight links statically against the MSVC C/C++ runtime (`/MT` in Release) so **no Visual C++ Redistributable installation is required**.

### Built-In Windows OS Libraries (Always Present on Windows 10/11)
| Library | Purpose |
| :--- | :--- |
| `kernel32.dll`, `user32.dll`, `gdi32.dll`, `advapi32.dll`, `shell32.dll`, `ole32.dll` | Win32 windowing, processes, storage IOCTLs, system tray, clipboard, COM |
| `comctl32.dll`, `comdlg32.dll`, `gdiplus.dll`, `uxtheme.dll`, `dwmapi.dll`, `windowscodecs.dll` | Classic native Win32 TreeView/ListView/StatusBar, Save dialogs, GDI+ vector toolbar icons, DWM frame timing, WIC PNG screenshots |
| `dxgi.dll` | Multi-GPU adapter discovery & VRAM capacities |
| `pdh.dll`, `psapi.dll`, `powrprof.dll` | CPU boost clocks, GPU engines, memory counters, disk throughput/latency, power plans |
| `setupapi.dll`, `cfgmgr32.dll` | Hierarchical hardware discovery, battery interfaces, monitor EDID |
| `iphlpapi.dll`, `ws2_32.dll` | Network adapters, 64-bit traffic stats, TCP tables, opt-in Ping & localhost metrics server |
| `bcrypt.dll`, `wintrust.dll` | Windows CNG SHA-256 hashing & offline Authenticode verification |

### Optional Dynamically Loaded Libraries (`LoadLibraryExW`)
IronSight **never bundles** proprietary vendor SDK DLLs. Absence of any optional DLL degrades gracefully without error:

| DLL | Vendor / Role | Behavior When Absent |
| :--- | :--- | :--- |
| `nvml.dll` | NVIDIA Management Library (installed with NVIDIA display driver) | Falls back to DXGI + Windows PDH GPU Engine & Adapter Memory counters |
| `wlanapi.dll` | Windows Native Wi-Fi API | Ethernet adapters monitored normally; Wi-Fi SSID/signal omitted |
| `tbs.dll` | Windows TPM Base Services | TPM reported as Not Detected |
| `wevtapi.dll` | Windows Event Log API | Event log scan gracefully skipped |
| `d3d11.dll` + `d3dcompiler_47.dll` | Direct3D 11 Compute Shader runtime | GPU Compute benchmark reports unavailable; all other benchmarks unaffected |

## External Third-Party Dependencies
**None (0 external libraries, 0 package managers, 0 bundled runtimes).**
