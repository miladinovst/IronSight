#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IRONSIGHT_VERSION_MAJOR 1
#define IRONSIGHT_VERSION_MINOR 1
#define IRONSIGHT_VERSION_PATCH 0
#define IRONSIGHT_VERSION_STRING "1.1.0"
#define IRONSIGHT_APP_NAME "IronSight"

typedef enum IsStatus {
    IS_OK = 0,
    IS_ERR_INVALID_ARG = -1,
    IS_ERR_UNSUPPORTED = -2,
    IS_ERR_ACCESS_DENIED = -3,
    IS_ERR_NOT_FOUND = -4,
    IS_ERR_IO = -5,
    IS_ERR_OUT_OF_MEMORY = -6,
    IS_ERR_TIMEOUT = -7,
    IS_ERR_BUSY = -8,
    IS_ERR_CORRUPT = -9,
    IS_ERR_INTERNAL = -10
} IsStatus;

typedef enum IsMeasurementType {
    IS_MEAS_MEASURED = 0,          /* Directly read from hardware / OS counter */
    IS_MEAS_CALCULATED = 1,        /* Derived mathematically from measured values */
    IS_MEAS_ESTIMATED = 2,         /* Modelled or inferred from indirect telemetry */
    IS_MEAS_PRIVILEGED_REQ = 3,    /* Requires elevated privileges or optional driver */
    IS_MEAS_UNSUPPORTED = 4        /* Not supported on this hardware/platform */
} IsMeasurementType;

typedef enum IsSensorQuality {
    IS_QUALITY_GOOD = 0,
    IS_QUALITY_DEGRADED = 1,
    IS_QUALITY_STALE = 2,
    IS_QUALITY_UNAVAILABLE = 3
} IsSensorQuality;

typedef enum IsSensorCategory {
    IS_CAT_SYSTEM = 0,
    IS_CAT_CPU = 1,
    IS_CAT_GPU = 2,
    IS_CAT_MEMORY = 3,
    IS_CAT_STORAGE = 4,
    IS_CAT_MOTHERBOARD = 5,
    IS_CAT_COOLING = 6,
    IS_CAT_POWER = 7,
    IS_CAT_BATTERY = 8,
    IS_CAT_NETWORK = 9,
    IS_CAT_GAMING = 10,
    IS_CAT_PLUGIN = 11
} IsSensorCategory;

typedef enum IsSensorUnit {
    IS_UNIT_NONE = 0,
    IS_UNIT_PERCENT,
    IS_UNIT_CELSIUS,
    IS_UNIT_MHZ,
    IS_UNIT_GHZ,
    IS_UNIT_MTS,
    IS_UNIT_VOLT,
    IS_UNIT_MILLIVOLT,
    IS_UNIT_WATT,
    IS_UNIT_MILLIWATT,
    IS_UNIT_MILLIWATT_HOUR,
    IS_UNIT_RPM,
    IS_UNIT_BYTES,
    IS_UNIT_MEGABYTES,
    IS_UNIT_GIGABYTES,
    IS_UNIT_MB_PER_SEC,
    IS_UNIT_GB_PER_SEC,
    IS_UNIT_MBPS,
    IS_UNIT_IOPS,
    IS_UNIT_MILLISECONDS,
    IS_UNIT_MICROSECONDS,
    IS_UNIT_NANOSECONDS,
    IS_UNIT_FPS,
    IS_UNIT_COUNT,
    IS_UNIT_HOURS,
    IS_UNIT_SECONDS,
    IS_UNIT_DBM
} IsSensorUnit;

typedef enum IsSeverity {
    IS_SEV_INFO = 0,
    IS_SEV_WARNING = 1,
    IS_SEV_CRITICAL = 2
} IsSeverity;

#ifdef __cplusplus
}
#endif
