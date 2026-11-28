# Optional Read-Only Hardware Telemetry Driver (`IronSightDrv`)

IronSight is **100% functional in standard user mode without any kernel driver**.

Certain hardware registers on x86-64 Windows systems (Intel Digital Thermal Sensor MSR `0x19C`, Intel RAPL energy MSRs `0x606`/`0x611`, AMD SMU thermal/power mailbox on Zen processors, and motherboard Super I/O fan/voltage chips) are restricted to Ring 0 by Windows kernel security.

## Security Design Requirements

Unlike legacy utilities that ship insecure arbitrary physical-memory / arbitrary-MSR read-write drivers (`WinRing0`), any optional IronSight kernel driver **must** satisfy all of the following invariants:

1. **Strictly Read-Only Telemetry**: Zero arbitrary physical memory reads/writes, zero arbitrary MSR reads/writes, zero arbitrary PCI config writes, zero kernel memory access.
2. **Narrow Hardware Allowlists**: Only explicitly enumerated read-only telemetry IOCTLs defined in `ironsight_ioctl.h` (`IOCTL_IS_GET_CPU_THERMAL`, `IOCTL_IS_GET_CPU_RAPL_ENERGY`) are exposed.
3. **Restricted Device ACL**: Device object created via `IoCreateDeviceSecure` with an SDDL restricting access to local administrators / authorized service accounts (`D:P(A;;GA;;;SY)(A;;GA;;;BA)`).
4. **Input Validation**: Every IOCTL validates input/output buffer lengths, CPU affinity index bounds, and hardware vendor/family support before executing a single privileged instruction.
5. **Production Signing**: Production Windows 10/11 x64 distribution with Secure Boot + HVCI enabled requires an EV Code-Signing Certificate and Microsoft Hardware Dev Center (WHQL) attestation signing.

## Validation Blocker Notice

Kernel driver compilation and production deployment require the **Windows Driver Kit (WDK)** and an **EV / WHQL code-signing pipeline**, which are not present in this local user-mode build environment. Accordingly, IronSight ships zero unsigned drivers, detects `\\.\IronSightDrv` dynamically if installed in the future, and clearly marks Ring-0-only metrics as `Privileged Req` in the UI and CLI.
