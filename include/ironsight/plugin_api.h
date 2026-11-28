#pragma once

#include "ironsight/types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IRONSIGHT_PLUGIN_API_VERSION 1u

typedef struct IsPluginSensorSample {
    const char* id;
    const char* hardware_id;
    const char* name;
    IsSensorCategory category;
    IsSensorUnit unit;
    IsMeasurementType measurement_type;
    double value;
    bool valid;
} IsPluginSensorSample;

typedef struct IsPluginInfo {
    uint32_t api_version;
    const char* name;
    const char* version;
    const char* author;
    const char* description;
} IsPluginInfo;

typedef void (*IsPluginPublishFn)(void* user_ctx, const IsPluginSensorSample* sample);

typedef struct IsPluginExports {
    IsStatus (*get_info)(IsPluginInfo* out_info);
    IsStatus (*initialize)(void);
    IsStatus (*poll_sensors)(IsPluginPublishFn publish_fn, void* user_ctx);
    void (*shutdown)(void);
} IsPluginExports;

/* Entry point exported by every IronSight native plugin DLL:
   __declspec(dllexport) IsStatus ironsight_plugin_entry(uint32_t host_api_version, IsPluginExports* out_exports); */
typedef IsStatus (*IsPluginEntryFn)(uint32_t host_api_version, IsPluginExports* out_exports);

#ifdef __cplusplus
}
#endif
