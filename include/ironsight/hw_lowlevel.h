#pragma once

#include "ironsight/types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IS_MAX_CACHES 8
#define IS_MAX_DIMMS 32
#define IS_MAX_CPU_CORES 256

typedef struct IsCacheInfo {
    uint8_t level;           /* 1, 2, 3 */
    uint8_t type;            /* 1=Data, 2=Instruction, 3=Unified */
    uint32_t size_kb;
    uint32_t line_size;
    uint32_t ways;
    uint32_t instance_count;
} IsCacheInfo;

typedef struct IsCpuFeatures {
    bool sse;
    bool sse2;
    bool sse3;
    bool ssse3;
    bool sse41;
    bool sse42;
    bool avx;
    bool avx2;
    bool avx512f;
    bool avx512dq;
    bool avx512bw;
    bool avx512vl;
    bool fma3;
    bool aes_ni;
    bool sha;
    bool bmi1;
    bool bmi2;
    bool popcnt;
    bool f16c;
    bool rdrand;
    bool rdseed;
    bool vmx;
    bool svm;
    bool hypervisor_present;
} IsCpuFeatures;

typedef struct IsCpuIdentity {
    char vendor[16];
    char brand[64];
    char architecture[32];
    char codename[64];
    char process_node[32];
    char socket_name[64];
    uint32_t family;
    uint32_t model;
    uint32_t stepping;
    uint32_t physical_cores;
    uint32_t logical_processors;
    uint32_t performance_cores;
    uint32_t efficiency_cores;
    uint32_t numa_nodes;
    uint32_t ccd_or_l3_groups;
    uint32_t base_mhz;
    uint32_t max_mhz;
    uint32_t cache_count;
    IsCacheInfo caches[IS_MAX_CACHES];
    IsCpuFeatures features;
    bool is_hybrid;
    bool is_intel;
    bool is_amd;
} IsCpuIdentity;

typedef struct IsDimmInfo {
    char device_locator[64];
    char bank_locator[64];
    char manufacturer[64];
    char part_number[64];
    char serial_number[64];
    char ddr_generation[24];
    char form_factor[24];
    uint64_t size_mb;
    uint32_t speed_mts;
    uint32_t configured_speed_mts;
    uint32_t configured_voltage_mv;
    uint16_t data_width_bits;
    uint16_t total_width_bits;
    bool is_ecc;
    bool populated;
} IsDimmInfo;

typedef struct IsSmbiosInfo {
    bool valid;
    uint8_t major_version;
    uint8_t minor_version;

    /* Type 0: BIOS */
    char bios_vendor[64];
    char bios_version[64];
    char bios_release_date[32];
    uint32_t bios_rom_size_kb;
    bool uefi_supported;

    /* Type 1: System */
    char sys_manufacturer[64];
    char sys_product[64];
    char sys_version[64];
    char sys_serial[64];
    char sys_sku[64];
    char sys_family[64];

    /* Type 2: Baseboard */
    char board_manufacturer[64];
    char board_product[64];
    char board_version[64];
    char board_serial[64];

    /* Type 3: Chassis */
    char chassis_manufacturer[64];
    char chassis_type[32];

    /* Type 4: Processor */
    char cpu_socket[64];
    uint32_t cpu_max_mhz;
    uint32_t cpu_current_mhz;
    uint32_t cpu_ext_clock_mhz;
    double cpu_voltage_v;

    /* Type 17: DIMMs */
    uint32_t dimm_slot_count;
    uint32_t dimm_populated_count;
    IsDimmInfo dimms[IS_MAX_DIMMS];
} IsSmbiosInfo;

typedef struct IsSecurityPosture {
    bool uefi_boot;
    bool secure_boot_enabled;
    bool tpm_present;
    char tpm_version[32];
    bool vbs_enabled;
    bool hvci_enabled;
    bool is_elevated;
    bool kernel_driver_loaded;
} IsSecurityPosture;

/* C17 low-level hardware query functions */
IsStatus is_query_cpu_identity(IsCpuIdentity* out);
IsStatus is_query_smbios_info(IsSmbiosInfo* out);
IsStatus is_query_security_posture(IsSecurityPosture* out);
uint64_t is_monotonic_time_us(void);
uint64_t is_wall_time_ms(void);
IsStatus is_sha256_bytes(const uint8_t* data, size_t len, uint8_t out_hash[32]);
void is_sha256_to_hex(const uint8_t hash[32], char out_hex[65]);
bool is_constant_time_equal(const void* a, const void* b, size_t len);
uint32_t is_crc32(const uint8_t* data, size_t len, uint32_t seed);

#ifdef __cplusplus
}
#endif
