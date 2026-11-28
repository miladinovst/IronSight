# Security Policy

## Core Security Invariants

IronSight is engineered with a least-privilege, offline-first security posture:

1. **No Mandatory Administrator Privileges**: All core monitoring, SMBIOS parsing, NVMe SMART health queries, DXGI/NVML GPU telemetry, network monitoring, and native benchmarks operate in standard user mode.
2. **No Unsafe Kernel/Hardware Bypass Drivers**: IronSight never bundles vulnerable third-party drivers (`WinRing0`, arbitrary physical memory mappers, arbitrary MSR/PCI write drivers) and never performs unsafe Embedded Controller (EC) or Super I/O I/O-port polling from user mode.
3. **Zero Hidden Network Activity**:
   - No telemetry, crash uploaders, analytics, ads, or auto-update beacons.
   - Authenticode signature checks (`WinVerifyTrust`) explicitly disable online CRL/OCSP network fetches (`WTD_REVOKE_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL`).
   - External Ping/DNS diagnostics execute only when explicitly invoked by the user.
   - Remote Prometheus/JSON monitoring is **disabled by default**, binds strictly to `127.0.0.1` by default, and refuses non-localhost binds unless a Bearer authentication token is configured (verified via constant-time comparison).
4. **Safe DLL Loading**: All optional Windows/vendor system libraries load via `LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)`.
5. **Explicit Plugin Trust Boundaries**: Native plugins run in-process (not sandboxed), are never auto-loaded, require explicit user approval, are verified against C ABI v1, and display their Windows CNG SHA-256 hash.
6. **Compiler & Linker Hardening**: Built with `/GS`, `/sdl`, `/guard:cf`, `/DYNAMICBASE`, `/NXCOMPAT`, and `/HIGHENTROPYVA`.
7. **Privacy Redaction**: Exported HTML and JSON reports support one-click serial-number redaction (`[REDACTED]`).

## Reporting a Vulnerability

If you discover a security vulnerability in IronSight, please open a private security advisory on GitHub or email the maintainer directly with reproduction steps. Do not publicly disclose exploitable details before a fix is available.
