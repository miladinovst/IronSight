# IronSight Native Plugin Architecture (C ABI v1)

IronSight provides an optional, versioned C ABI (`include/ironsight/plugin_api.h`) allowing developers to contribute custom sensor providers without modifying the core executable.

## Trust Boundaries & Security Notice

- **In-Process Execution**: Native DLL plugins execute inside the IronSight process address space and are **not sandboxed**.
- **Explicit Approval Only**: IronSight never auto-loads DLLs from disk or search paths.
- **Verification**: Before initializing a plugin, `PluginManager` hashes the DLL via Windows CNG (`SHA-256`) and verifies `IRONSIGHT_PLUGIN_API_VERSION == 1`.

## Implementing a Plugin

Export a single C function `ironsight_plugin_entry`:

```c
#include "ironsight/plugin_api.h"

__declspec(dllexport) IsStatus ironsight_plugin_entry(
    uint32_t host_api_version,
    IsPluginExports* out_exports)
{
    if (host_api_version != IRONSIGHT_PLUGIN_API_VERSION || !out_exports)
        return IS_ERR_UNSUPPORTED;

    out_exports->get_info = my_get_info;
    out_exports->initialize = my_init;
    out_exports->poll_sensors = my_poll;
    out_exports->shutdown = my_shutdown;
    return IS_OK;
}
```

See [plugins/sample_plugin/sample_plugin.c](../plugins/sample_plugin/sample_plugin.c) for a complete working reference plugin built automatically as `sample_plugin.dll` and verified in `ironsight_tests.exe`.
