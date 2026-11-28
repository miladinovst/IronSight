# Hardware Compatibility Matrix

IronSight strictly distinguishes between **Confirmed** (tested on physical hardware), **Partial** (core telemetry confirmed; some vendor metrics require optional DLL or signed driver), **Privileged Required** (needs optional signed kernel driver), and **Untested** (implemented via documented APIs, awaiting physical test hardware).

## Verified Reference Hardware

| Platform / Component | Status | Telemetry Confirmed | Limitations / Blockers |
| :--- | :---: | :--- | :--- |
| **AMD Ryzen 9 5900X (Zen 3, 12C/24T)** | **Confirmed** | CPUID brand/codename/7nm/ISA/L1-L3/CCD topology, per-thread load (24T), effective boost clock (PDH), native AVX2 FMA3 benchmark | Direct die temp & RAPL/SMU package power marked `Privileged Req` in user-mode without signed WDK driver |
| **NVIDIA GeForce RTX 3060 Ti (Ampere)** | **Confirmed** | Dynamic `nvml.dll` + DXGI + PDH: GPU temp, fan %, power W / limit, core/mem clocks, VRAM used/total, enc/dec util, PCIe gen/width/throughput, P-state, throttle reasons, D3D11 Compute (12.7 TFLOPS) | None |
| **MSI B550-A PRO (MS-7C56) + DDR4** | **Confirmed** | Raw SMBIOS Type 0/1/2/3/4/17 (BIOS, baseboard, DIMM slots/DDR4/MT/s/part numbers), UEFI, Secure Boot, TPM 2.0 | Direct Super I/O chassis fan & VRM register polling intentionally disabled in user-mode for safety |
| **Crucial P3 Plus 2 TB NVMe (`CT2000P3PSSD8`)** | **Confirmed** | NVMe SMART Log Page `0x02` (temp 38.9 °C, wear 6%, spare %, 24.4 TBW, 12,435 POH, power cycles, media errors), PDH read/write MB/s & latency, uncached `NO_BUFFERING` benchmark | None |
| **Windows 11 Pro 25H2 (Build 26200 x64)** | **Confirmed** | Win32/Direct2D/DirectWrite/WIC, DWM 240 Hz frame-time capture, IP Helper, SetupAPI (99 devices), EDID (Alienware AW2525HM), 7-day Event Log scan | None |

## Broad Platform Matrix

| Hardware Class | Status | Notes |
| :--- | :---: | :--- |
| **Intel Core (Skylake – Arrow/Lunar Lake, Hybrid P/E)** | **Partial (Untested on Hybrid Hardware)** | CPUID leaf `0x16`, hybrid `EfficiencyClass` P/E core counters, AVX2/AVX-512 detection implemented via standard Win32/CPUID APIs; physical hybrid validation pending |
| **AMD Radeon GPUs (RDNA 2/3/4)** | **Partial (Untested)** | Full DXGI + Windows PDH 3D/Copy/Encode/Decode/VRAM telemetry works universally without vendor DLLs; optional ADLX vendor thermal/clock binding planned |
| **Intel Arc & Integrated GPUs** | **Partial (Untested)** | Full DXGI + Windows PDH GPU Engine & Adapter Memory monitoring works out of the box; optional IGCL binding planned |
| **Laptop Batteries (ACPI Smart Battery)** | **Implemented (Untested on Laptop)** | Uses standard `GetSystemPowerStatus` + `GUID_DEVCLASS_BATTERY` IOCTLs; Battery page auto-hides cleanly on desktops |
| **SATA SSD / HDD / USB Storage** | **Partial** | `StorageDeviceProperty`, `StorageDeviceSeekPenaltyProperty`, `StorageDeviceTemperatureProperty`, volumes & PDH throughput work universally |
| **Optional Signed Kernel Driver (`driver/`)** | **Validation Blocker** | Read-only allowlisted IOCTL contract is documented in `driver/`; production deployment requires an EV Code-Signing Certificate and Microsoft WHQL attestation signing |
| **Linux (x86_64 & ARM64 — Ubuntu / Debian / Arch / Fedora)** | **Confirmed (CI Verified on GCC & Clang)** | Native `/proc/stat`, `cpufreq`, `/sys/class/hwmon` (real CPU/motherboard temps & fan RPMs without root), dynamic `libnvidia-ml.so.1` + DRM sysfs (`amdgpu`/`i915`), `/proc/meminfo`, `/sys/block` + `/proc/diskstats`, `/sys/class/power_supply`, `getifaddrs` + `/proc/net/dev`, `/proc/<pid>`, `.ists` TSDB, Prometheus server, `dlopen` C ABI v1 plugins, `ironsight-cli watch` live terminal dashboard | D3D11 GPU compute benchmark is Windows-only |
| **iOS (iPhone / iPad)** | **Unsupported (Platform Sandbox Restriction)** | N/A | Apple's iOS App Sandbox prohibits reading hardware temperatures, clocks, SMART/NVMe health, SMBIOS, PCIe/USB inventories, and system process lists |
| **Virtual Machines (Hyper-V, VMware, KVM)** | **Partial** | Hypervisor bit detected via CPUID; OS-exposed CPU, memory, virtual disk, and network telemetry supported |
