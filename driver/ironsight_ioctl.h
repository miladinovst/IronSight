#pragma once

/*
 * IronSight Optional Read-Only Kernel Telemetry Driver IOCTL Contract
 * Strictly allowlisted, read-only operations — NO arbitrary MSR, I/O port,
 * PCI write, or physical memory primitives are permitted.
 */

#include <stdint.h>

#define IRONSIGHT_DRV_DEVICE_NAME   L"\\Device\\IronSightDrv"
#define IRONSIGHT_DRV_SYMLINK_NAME  L"\\DosDevices\\IronSightDrv"
#define IRONSIGHT_DRV_USER_PATH     L"\\\\.\\IronSightDrv"

#define FILE_DEVICE_IRONSIGHT       0x8192u

/* Read-only, METHOD_BUFFERED, FILE_READ_ACCESS */
#define IOCTL_IS_GET_DRIVER_VERSION 0x81922000u
#define IOCTL_IS_GET_CPU_THERMAL    0x81922004u
#define IOCTL_IS_GET_CPU_RAPL       0x81922008u

typedef struct IsDrvVersionReply {
    uint32_t major;
    uint32_t minor;
    uint32_t abi_version;
    uint32_t capabilities_mask;
} IsDrvVersionReply;

typedef struct IsDrvCpuThermalReq {
    uint32_t logical_cpu_index;
} IsDrvCpuThermalReq;

typedef struct IsDrvCpuThermalReply {
    int32_t temp_millicelsius;
    int32_t tjmax_millicelsius;
    uint32_t thermal_throttle_flag;
    uint32_t valid;
} IsDrvCpuThermalReply;

typedef struct IsDrvCpuRaplReply {
    uint64_t package_energy_uj;
    uint64_t cores_energy_uj;
    uint32_t valid;
    uint32_t reserved;
} IsDrvCpuRaplReply;
