# Contributing to IronSight

Contributions are welcome from hardware enthusiasts, C/C++ engineers, UI designers, and testers.

## Engineering Standards

- **Languages**: C17 for low-level hardware/security modules (`*.c`); C++23 for engine, analytics, and UI (`*.cpp`).
- **Zero Mandatory Dependencies**: Do not add external libraries, frameworks, or package managers unless strictly justified and documented in `DEPENDENCIES.md`.
- **Zero Warnings**: All commits must compile cleanly with zero warnings at MSVC `/W4` and pass all 10 suites in `ironsight_tests.exe`.
- **No Fabricated Readings**: Every sensor value must come from a real hardware/OS API or deterministic calculation from real readings. Unsupported or privileged metrics must be explicitly tagged (`IS_MEAS_PRIVILEGED_REQ` / `IS_MEAS_UNSUPPORTED`).
- **Formatting**: Follow `.clang-format` and `.editorconfig` (4-space indentation, UTF-8, LF or CRLF handled by `.gitattributes`).

## Local Development Workflow

```powershell
# Build Release, run all 10 verification suites, and launch IronSight.exe
.\build.ps1 -Test -RunGui
```

## Pull Request Checklist
1. Describe what hardware or subsystem was tested (CPU, GPU, Windows build).
2. Confirm `.\build.ps1 -Test` passes with 0 warnings and 0 failures.
3. Update `docs/COMPATIBILITY.md` if you validated new hardware configurations.
