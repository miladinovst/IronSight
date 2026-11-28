#include "ironsight/plugin_api.h"
#include <windows.h>

static IsStatus sample_get_info(IsPluginInfo* out_info) {
    if (!out_info) return IS_ERR_INVALID_ARG;
    out_info->api_version = IRONSIGHT_PLUGIN_API_VERSION;
    out_info->name = "IronSight Reference Sample Plugin";
    out_info->version = "1.0.0";
    out_info->author = "IronSight Contributors";
    out_info->description = "Demonstrates the versioned C ABI v1 sensor provider interface using OS tick counter.";
    return IS_OK;
}

static IsStatus sample_init(void) {
    return IS_OK;
}

static IsStatus sample_poll(IsPluginPublishFn publish_fn, void* user_ctx) {
    if (!publish_fn) return IS_ERR_INVALID_ARG;
    IsPluginSensorSample s;
    s.id = "plugin.sample.uptime_min";
    s.hardware_id = "plugin_sample";
    s.name = "System Uptime (Plugin Reference)";
    s.category = IS_CAT_PLUGIN;
    s.unit = IS_UNIT_COUNT;
    s.measurement_type = IS_MEAS_MEASURED;
    s.value = (double)(GetTickCount64() / 60000ULL);
    s.valid = true;
    publish_fn(user_ctx, &s);
    return IS_OK;
}

static void sample_shutdown(void) {}

__declspec(dllexport) IsStatus ironsight_plugin_entry(uint32_t host_api_version, IsPluginExports* out_exports) {
    if (host_api_version != IRONSIGHT_PLUGIN_API_VERSION || !out_exports) {
        return IS_ERR_UNSUPPORTED;
    }
    out_exports->get_info = sample_get_info;
    out_exports->initialize = sample_init;
    out_exports->poll_sensors = sample_poll;
    out_exports->shutdown = sample_shutdown;
    return IS_OK;
}
