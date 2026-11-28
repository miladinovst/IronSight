#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ironsight/hw_lowlevel.h"

static void trim_inplace(char* s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    char* p = s;
    while (*p == ' ' || *p == '\t') ++p;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static void copy_str_safe(char* dst, size_t dst_cap, const char* src) {
    if (!dst || dst_cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dst_cap) n = dst_cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    trim_inplace(dst);
}

static void decode_codename(IsCpuIdentity* out) {
    if (out->is_amd) {
        if (out->family == 0x17) {
            if (out->model <= 0x1F) {
                copy_str_safe(out->codename, sizeof(out->codename), "Zen / Zen+ (Summit / Pinnacle Ridge)");
                copy_str_safe(out->process_node, sizeof(out->process_node), "14nm / 12nm FinFET");
            } else {
                copy_str_safe(out->codename, sizeof(out->codename), "Zen 2 (Matisse / Renoir / Rome)");
                copy_str_safe(out->process_node, sizeof(out->process_node), "7nm TSMC");
            }
        } else if (out->family == 0x19) {
            if (out->model == 0x21 || out->model == 0x50 || out->model == 0x01 || out->model == 0x08) {
                copy_str_safe(out->codename, sizeof(out->codename), "Zen 3 (Vermeer / Cezanne / Milan)");
                copy_str_safe(out->process_node, sizeof(out->process_node), "7nm TSMC");
            } else if (out->model == 0x44 || out->model == 0x40) {
                copy_str_safe(out->codename, sizeof(out->codename), "Zen 3+ (Rembrandt)");
                copy_str_safe(out->process_node, sizeof(out->process_node), "6nm TSMC");
            } else {
                copy_str_safe(out->codename, sizeof(out->codename), "Zen 4 (Raphael / Phoenix / Genoa)");
                copy_str_safe(out->process_node, sizeof(out->process_node), "5nm / 4nm TSMC");
            }
        } else if (out->family == 0x1A) {
            copy_str_safe(out->codename, sizeof(out->codename), "Zen 5 (Granite Ridge / Strix Point / Turin)");
            copy_str_safe(out->process_node, sizeof(out->process_node), "4nm TSMC");
        } else {
            copy_str_safe(out->codename, sizeof(out->codename), "AMD x86-64");
            copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
        }
    } else if (out->is_intel) {
        if (out->family == 6) {
            switch (out->model) {
                case 0x4E: case 0x5E:
                    copy_str_safe(out->codename, sizeof(out->codename), "Skylake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "14nm");
                    break;
                case 0x8E: case 0x9E:
                    copy_str_safe(out->codename, sizeof(out->codename), "Kaby Lake / Coffee Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "14nm++");
                    break;
                case 0xA5: case 0xA6:
                    copy_str_safe(out->codename, sizeof(out->codename), "Comet Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "14nm+++");
                    break;
                case 0xA7:
                    copy_str_safe(out->codename, sizeof(out->codename), "Rocket Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "14nm");
                    break;
                case 0x8C: case 0x8D:
                    copy_str_safe(out->codename, sizeof(out->codename), "Tiger Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "10nm SuperFin");
                    break;
                case 0x97: case 0x9A:
                    copy_str_safe(out->codename, sizeof(out->codename), "Alder Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "Intel 7");
                    break;
                case 0xB7: case 0xBA: case 0xBF:
                    copy_str_safe(out->codename, sizeof(out->codename), "Raptor Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "Intel 7");
                    break;
                case 0xAA: case 0xAC:
                    copy_str_safe(out->codename, sizeof(out->codename), "Meteor Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "Intel 4");
                    break;
                case 0xC5: case 0xC6:
                    copy_str_safe(out->codename, sizeof(out->codename), "Arrow Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "TSMC N3B");
                    break;
                case 0xBD:
                    copy_str_safe(out->codename, sizeof(out->codename), "Lunar Lake");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "TSMC N3B");
                    break;
                default:
                    copy_str_safe(out->codename, sizeof(out->codename), "Intel Core / Xeon");
                    copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
                    break;
            }
        } else {
            copy_str_safe(out->codename, sizeof(out->codename), "Intel x86-64");
            copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
        }
    } else {
        copy_str_safe(out->codename, sizeof(out->codename), "x86-64 Processor");
        copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
    }
}

static void add_or_accumulate_cache(IsCpuIdentity* out, uint8_t level, uint8_t type, uint32_t size_kb, uint32_t line_size, uint32_t ways) {
    for (uint32_t i = 0; i < out->cache_count; ++i) {
        if (out->caches[i].level == level && out->caches[i].type == type && out->caches[i].size_kb == size_kb) {
            out->caches[i].instance_count++;
            return;
        }
    }
    if (out->cache_count < IS_MAX_CACHES) {
        IsCacheInfo* c = &out->caches[out->cache_count++];
        c->level = level;
        c->type = type;
        c->size_kb = size_kb;
        c->line_size = line_size;
        c->ways = ways;
        c->instance_count = 1;
    }
}

IsStatus is_query_cpu_identity(IsCpuIdentity* out) {
    if (!out) return IS_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    copy_str_safe(out->architecture, sizeof(out->architecture), "x86-64");

    int regs[4] = {0};
    __cpuid(regs, 0);
    int max_leaf = regs[0];
    memcpy(out->vendor + 0, &regs[1], 4);
    memcpy(out->vendor + 4, &regs[3], 4);
    memcpy(out->vendor + 8, &regs[2], 4);
    out->vendor[12] = '\0';

    out->is_intel = (strcmp(out->vendor, "GenuineIntel") == 0);
    out->is_amd = (strcmp(out->vendor, "AuthenticAMD") == 0);

    if (max_leaf >= 1) {
        __cpuid(regs, 1);
        uint32_t eax = (uint32_t)regs[0];
        uint32_t ecx = (uint32_t)regs[2];
        uint32_t edx = (uint32_t)regs[3];

        uint32_t base_family = (eax >> 8) & 0xF;
        uint32_t base_model = (eax >> 4) & 0xF;
        uint32_t ext_family = (eax >> 20) & 0xFF;
        uint32_t ext_model = (eax >> 16) & 0xF;

        out->stepping = eax & 0xF;
        out->family = (base_family == 0xF) ? (base_family + ext_family) : base_family;
        out->model = (base_family == 6 || base_family == 0xF) ? ((ext_model << 4) + base_model) : base_model;

        out->features.sse = (edx & (1u << 25)) != 0;
        out->features.sse2 = (edx & (1u << 26)) != 0;
        out->features.sse3 = (ecx & (1u << 0)) != 0;
        out->features.ssse3 = (ecx & (1u << 9)) != 0;
        out->features.fma3 = (ecx & (1u << 12)) != 0;
        out->features.sse41 = (ecx & (1u << 19)) != 0;
        out->features.sse42 = (ecx & (1u << 20)) != 0;
        out->features.popcnt = (ecx & (1u << 23)) != 0;
        out->features.aes_ni = (ecx & (1u << 25)) != 0;
        out->features.avx = (ecx & (1u << 28)) != 0;
        out->features.f16c = (ecx & (1u << 29)) != 0;
        out->features.rdrand = (ecx & (1u << 30)) != 0;
        out->features.vmx = (ecx & (1u << 5)) != 0;
        out->features.hypervisor_present = (ecx & (1u << 31)) != 0;
    }

    if (max_leaf >= 7) {
        __cpuidex(regs, 7, 0);
        uint32_t ebx = (uint32_t)regs[1];
        uint32_t edx = (uint32_t)regs[3];
        out->features.bmi1 = (ebx & (1u << 3)) != 0;
        out->features.avx2 = (ebx & (1u << 5)) != 0;
        out->features.bmi2 = (ebx & (1u << 8)) != 0;
        out->features.avx512f = (ebx & (1u << 16)) != 0;
        out->features.avx512dq = (ebx & (1u << 17)) != 0;
        out->features.rdseed = (ebx & (1u << 18)) != 0;
        out->features.sha = (ebx & (1u << 29)) != 0;
        out->features.avx512bw = (ebx & (1u << 30)) != 0;
        out->features.avx512vl = (ebx & (1u << 31)) != 0;
        out->is_hybrid = (edx & (1u << 15)) != 0;
    }

    if (max_leaf >= 0x16) {
        __cpuid(regs, 0x16);
        if (regs[0] > 0 && regs[0] < 10000) out->base_mhz = (uint32_t)regs[0];
        if (regs[1] > 0 && regs[1] < 10000) out->max_mhz = (uint32_t)regs[1];
    }

    /* Extended CPUID for brand string and SVM */
    __cpuid(regs, (int)0x80000000u);
    uint32_t max_ext = (uint32_t)regs[0];
    if (max_ext >= 0x80000001u) {
        __cpuid(regs, (int)0x80000001u);
        out->features.svm = (((uint32_t)regs[2]) & (1u << 2)) != 0;
    }
    if (max_ext >= 0x80000004u) {
        char brand_buf[49];
        memset(brand_buf, 0, sizeof(brand_buf));
        __cpuid((int*)(brand_buf + 0), (int)0x80000002u);
        __cpuid((int*)(brand_buf + 16), (int)0x80000003u);
        __cpuid((int*)(brand_buf + 32), (int)0x80000004u);
        copy_str_safe(out->brand, sizeof(out->brand), brand_buf);
    }

    decode_codename(out);

    /* Query exact topology, caches, hybrid P/E cores, NUMA nodes via Win32 API */
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationAll, NULL, &len);
    if (len > 0) {
        BYTE* buf = (BYTE*)malloc(len);
        if (buf && GetLogicalProcessorInformationEx(RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len)) {
            DWORD offset = 0;
            uint8_t max_eff_class = 0;
            /* First pass: find max EfficiencyClass for hybrid detection */
            while (offset < len) {
                PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + offset);
                if (info->Relationship == RelationProcessorCore) {
                    if (info->Processor.EfficiencyClass > max_eff_class) {
                        max_eff_class = info->Processor.EfficiencyClass;
                    }
                }
                offset += info->Size;
            }
            if (max_eff_class > 0) out->is_hybrid = true;

            offset = 0;
            while (offset < len) {
                PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + offset);
                if (info->Relationship == RelationProcessorCore) {
                    out->physical_cores++;
                    if (out->is_hybrid) {
                        if (info->Processor.EfficiencyClass >= max_eff_class) {
                            out->performance_cores++;
                        } else {
                            out->efficiency_cores++;
                        }
                    } else {
                        out->performance_cores++;
                    }
                    for (WORD g = 0; g < info->Processor.GroupCount; ++g) {
                        KAFFINITY mask = info->Processor.GroupMask[g].Mask;
                        while (mask) {
                            out->logical_processors += (uint32_t)(mask & 1);
                            mask >>= 1;
                        }
                    }
                } else if (info->Relationship == RelationNumaNode) {
                    out->numa_nodes++;
                } else if (info->Relationship == RelationCache) {
                    uint8_t ctype = 3;
                    if (info->Cache.Type == CacheData) ctype = 1;
                    else if (info->Cache.Type == CacheInstruction) ctype = 2;
                    else ctype = 3;
                    uint32_t kb = (uint32_t)(info->Cache.CacheSize / 1024);
                    if (kb > 0) {
                        add_or_accumulate_cache(out, info->Cache.Level, ctype, kb, info->Cache.LineSize, info->Cache.Associativity);
                    }
                    if (info->Cache.Level == 3) {
                        out->ccd_or_l3_groups++;
                    }
                }
                offset += info->Size;
            }
        }
        free(buf);
    }

    if (out->logical_processors == 0) {
        SYSTEM_INFO si;
        GetNativeSystemInfo(&si);
        out->logical_processors = si.dwNumberOfProcessors;
        out->physical_cores = si.dwNumberOfProcessors;
    }
    if (out->numa_nodes == 0) out->numa_nodes = 1;

    /* Read nominal MHz from registry if CPUID 0x16 was absent (e.g. AMD Zen) */
    if (out->base_mhz == 0) {
        HKEY hk = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
            DWORD mhz = 0, sz = sizeof(mhz);
            if (RegQueryValueExA(hk, "~MHz", NULL, NULL, (LPBYTE)&mhz, &sz) == ERROR_SUCCESS) {
                out->base_mhz = mhz;
            }
            RegCloseKey(hk);
        }
    }

    return IS_OK;
}

/* --- Raw SMBIOS Table Parser --- */
typedef struct RawSmbiosHeader {
    BYTE Used20CallingMethod;
    BYTE SMBIOSMajorVersion;
    BYTE SMBIOSMinorVersion;
    BYTE DmiRevision;
    DWORD Length;
} RawSmbiosHeader;

static const char* smbios_get_string(const BYTE* struct_start, const BYTE* table_end, BYTE str_index) {
    if (str_index == 0) return "";
    BYTE struct_len = struct_start[1];
    const BYTE* p = struct_start + struct_len;
    BYTE idx = 1;
    while (p < table_end) {
        if (*p == 0) break;
        if (idx == str_index) return (const char*)p;
        while (p < table_end && *p != 0) ++p;
        if (p < table_end) ++p;
        idx++;
    }
    return "";
}

static const char* smbios_ddr_name(BYTE type) {
    switch (type) {
        case 0x12: return "DDR";
        case 0x13: return "DDR2";
        case 0x18: return "DDR3";
        case 0x1A: return "DDR4";
        case 0x1B: return "LPDDR";
        case 0x1C: return "LPDDR2";
        case 0x1D: return "LPDDR3";
        case 0x1E: return "LPDDR4";
        case 0x22: return "DDR5";
        case 0x23: return "LPDDR5";
        default: return "Unknown";
    }
}

static const char* smbios_form_factor(BYTE ff) {
    switch (ff) {
        case 0x09: return "DIMM";
        case 0x0D: return "SO-DIMM";
        case 0x0C: return "RIMM";
        case 0x0B: return "Row of chips";
        case 0x0F: return "FB-DIMM";
        default: return "Other";
    }
}

static const char* smbios_chassis_name(BYTE ct) {
    switch (ct & 0x7F) {
        case 0x03: return "Desktop";
        case 0x04: return "Low Profile Desktop";
        case 0x06: return "Mini Tower";
        case 0x07: return "Tower";
        case 0x08: return "Portable";
        case 0x09: return "Laptop";
        case 0x0A: return "Notebook";
        case 0x0D: return "All-in-One";
        case 0x0E: return "Sub-Notebook";
        case 0x11: return "Main Server Chassis";
        case 0x17: return "Rack Mount Chassis";
        case 0x1F: return "Convertible";
        case 0x20: return "Detachable";
        case 0x23: return "Mini PC";
        default: return "Standard Chassis";
    }
}

static const char* decode_jedec_vendor(const char* raw) {
    if (!raw || !raw[0]) return "Unknown";
    if (strcmp(raw, "029E") == 0 || strcmp(raw, "029e") == 0) return "Corsair";
    if (strcmp(raw, "04CD") == 0 || strcmp(raw, "04cd") == 0) return "G.Skill";
    if (strcmp(raw, "80CE") == 0 || strcmp(raw, "00CE") == 0 || strcmp(raw, "80ce") == 0) return "Samsung";
    if (strcmp(raw, "80AD") == 0 || strcmp(raw, "00AD") == 0 || strcmp(raw, "80ad") == 0) return "SK Hynix";
    if (strcmp(raw, "802C") == 0 || strcmp(raw, "002C") == 0 || strcmp(raw, "802c") == 0) return "Micron";
    if (strcmp(raw, "0198") == 0 || strcmp(raw, "8098") == 0) return "Kingston";
    if (strcmp(raw, "059B") == 0 || strcmp(raw, "859B") == 0) return "Crucial";
    if (strcmp(raw, "04CB") == 0) return "ADATA";
    if (strcmp(raw, "04EF") == 0) return "Team Group";
    if (strcmp(raw, "0502") == 0) return "Patriot";
    return raw;
}

IsStatus is_query_smbios_info(IsSmbiosInfo* out) {
    if (!out) return IS_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));

    DWORD sig = 'RSMB';
    UINT sz = GetSystemFirmwareTable(sig, 0, NULL, 0);
    if (sz < sizeof(RawSmbiosHeader)) return IS_ERR_UNSUPPORTED;

    BYTE* buf = (BYTE*)malloc(sz);
    if (!buf) return IS_ERR_OUT_OF_MEMORY;

    if (GetSystemFirmwareTable(sig, 0, buf, sz) != sz) {
        free(buf);
        return IS_ERR_IO;
    }

    const RawSmbiosHeader* hdr = (const RawSmbiosHeader*)buf;
    out->valid = true;
    out->major_version = hdr->SMBIOSMajorVersion;
    out->minor_version = hdr->SMBIOSMinorVersion;

    const BYTE* p = buf + sizeof(RawSmbiosHeader);
    const BYTE* end = buf + sizeof(RawSmbiosHeader) + hdr->Length;
    if (end > buf + sz) end = buf + sz;

    while (p + 4 <= end) {
        BYTE type = p[0];
        BYTE length = p[1];
        if (length < 4 || p + length > end) break;
        if (type == 127) break; /* End of table */

        if (type == 0 && length >= 0x12) {
            copy_str_safe(out->bios_vendor, sizeof(out->bios_vendor), smbios_get_string(p, end, p[0x04]));
            copy_str_safe(out->bios_version, sizeof(out->bios_version), smbios_get_string(p, end, p[0x05]));
            copy_str_safe(out->bios_release_date, sizeof(out->bios_release_date), smbios_get_string(p, end, p[0x08]));
            out->bios_rom_size_kb = (uint32_t)(p[0x09] + 1) * 64u;
            if (length >= 0x14) {
                out->uefi_supported = (p[0x13] & (1u << 3)) != 0;
            }
        } else if (type == 1 && length >= 0x08) {
            copy_str_safe(out->sys_manufacturer, sizeof(out->sys_manufacturer), smbios_get_string(p, end, p[0x04]));
            copy_str_safe(out->sys_product, sizeof(out->sys_product), smbios_get_string(p, end, p[0x05]));
            copy_str_safe(out->sys_version, sizeof(out->sys_version), smbios_get_string(p, end, p[0x06]));
            copy_str_safe(out->sys_serial, sizeof(out->sys_serial), smbios_get_string(p, end, p[0x07]));
            if (length >= 0x1B) {
                copy_str_safe(out->sys_sku, sizeof(out->sys_sku), smbios_get_string(p, end, p[0x19]));
                copy_str_safe(out->sys_family, sizeof(out->sys_family), smbios_get_string(p, end, p[0x1A]));
            }
        } else if (type == 2 && length >= 0x08) {
            copy_str_safe(out->board_manufacturer, sizeof(out->board_manufacturer), smbios_get_string(p, end, p[0x04]));
            copy_str_safe(out->board_product, sizeof(out->board_product), smbios_get_string(p, end, p[0x05]));
            copy_str_safe(out->board_version, sizeof(out->board_version), smbios_get_string(p, end, p[0x06]));
            copy_str_safe(out->board_serial, sizeof(out->board_serial), smbios_get_string(p, end, p[0x07]));
        } else if (type == 3 && length >= 0x06) {
            copy_str_safe(out->chassis_manufacturer, sizeof(out->chassis_manufacturer), smbios_get_string(p, end, p[0x04]));
            copy_str_safe(out->chassis_type, sizeof(out->chassis_type), smbios_chassis_name(p[0x05]));
        } else if (type == 4 && length >= 0x1A) {
            if (out->cpu_socket[0] == '\0') {
                copy_str_safe(out->cpu_socket, sizeof(out->cpu_socket), smbios_get_string(p, end, p[0x04]));
                uint16_t ext_clk = (uint16_t)(p[0x12] | ((uint16_t)p[0x13] << 8));
                uint16_t max_spd = (uint16_t)(p[0x14] | ((uint16_t)p[0x15] << 8));
                uint16_t cur_spd = (uint16_t)(p[0x16] | ((uint16_t)p[0x17] << 8));
                out->cpu_ext_clock_mhz = ext_clk;
                out->cpu_max_mhz = max_spd;
                out->cpu_current_mhz = cur_spd;
                BYTE volt = p[0x11];
                if (volt & 0x80) {
                    out->cpu_voltage_v = (double)(volt & 0x7F) / 10.0;
                }
            }
        } else if (type == 17 && length >= 0x15 && out->dimm_slot_count < IS_MAX_DIMMS) {
            IsDimmInfo* d = &out->dimms[out->dimm_slot_count++];
            memset(d, 0, sizeof(*d));

            uint16_t total_w = (uint16_t)(p[0x08] | ((uint16_t)p[0x09] << 8));
            uint16_t data_w = (uint16_t)(p[0x0A] | ((uint16_t)p[0x0B] << 8));
            uint16_t size_field = (uint16_t)(p[0x0C] | ((uint16_t)p[0x0D] << 8));

            if (total_w != 0xFFFF) d->total_width_bits = total_w;
            if (data_w != 0xFFFF) d->data_width_bits = data_w;
            d->is_ecc = (d->total_width_bits > d->data_width_bits && d->data_width_bits >= 64);

            uint64_t size_mb = 0;
            if (size_field != 0 && size_field != 0xFFFF) {
                if (size_field == 0x7FFF && length >= 0x20) {
                    uint32_t ext_mb = (uint32_t)p[0x1C] | ((uint32_t)p[0x1D] << 8) |
                                      ((uint32_t)p[0x1E] << 16) | ((uint32_t)p[0x1F] << 24);
                    size_mb = ext_mb & 0x7FFFFFFFu;
                } else if (size_field & 0x8000) {
                    size_mb = (size_field & 0x7FFF) / 1024u;
                } else {
                    size_mb = size_field;
                }
            }
            d->size_mb = size_mb;
            d->populated = (size_mb > 0);
            if (d->populated) out->dimm_populated_count++;

            copy_str_safe(d->form_factor, sizeof(d->form_factor), smbios_form_factor(p[0x0E]));
            copy_str_safe(d->device_locator, sizeof(d->device_locator), smbios_get_string(p, end, p[0x10]));
            copy_str_safe(d->bank_locator, sizeof(d->bank_locator), smbios_get_string(p, end, p[0x11]));
            copy_str_safe(d->ddr_generation, sizeof(d->ddr_generation), smbios_ddr_name(p[0x12]));

            if (length >= 0x17) {
                d->speed_mts = (uint32_t)(p[0x15] | ((uint32_t)p[0x16] << 8));
            }
            if (length >= 0x1B) {
                const char* mfg = smbios_get_string(p, end, p[0x17]);
                copy_str_safe(d->manufacturer, sizeof(d->manufacturer), decode_jedec_vendor(mfg));
                copy_str_safe(d->serial_number, sizeof(d->serial_number), smbios_get_string(p, end, p[0x18]));
                copy_str_safe(d->part_number, sizeof(d->part_number), smbios_get_string(p, end, p[0x1A]));
            }
            if (length >= 0x22) {
                d->configured_speed_mts = (uint32_t)(p[0x20] | ((uint32_t)p[0x21] << 8));
            }
            if (length >= 0x28) {
                d->configured_voltage_mv = (uint32_t)(p[0x26] | ((uint32_t)p[0x27] << 8));
            }
            if (d->configured_speed_mts == 0) d->configured_speed_mts = d->speed_mts;
        }

        /* Advance past unformatted string section ending in \0\0 */
        const BYTE* next = p + length;
        while (next + 1 < end && !(next[0] == 0 && next[1] == 0)) {
            ++next;
        }
        p = next + 2;
    }

    free(buf);
    return IS_OK;
}

uint64_t is_monotonic_time_us(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (uint64_t)((now.QuadPart * 1000000LL) / (freq.QuadPart ? freq.QuadPart : 1));
}

uint64_t is_wall_time_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    /* Convert 100-ns intervals since 1601-01-01 to Unix epoch milliseconds */
    const uint64_t epoch_diff_100ns = 116444736000000000ULL;
    if (u.QuadPart < epoch_diff_100ns) return 0;
    return (u.QuadPart - epoch_diff_100ns) / 10000ULL;
}

bool is_constant_time_equal(const void* a, const void* b, size_t len) {
    if (!a || !b) return false;
    const volatile uint8_t* pa = (const volatile uint8_t*)a;
    const volatile uint8_t* pb = (const volatile uint8_t*)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) {
        diff |= (uint8_t)(pa[i] ^ pb[i]);
    }
    return diff == 0;
}

uint32_t is_crc32(const uint8_t* data, size_t len, uint32_t seed) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        init = true;
    }
    uint32_t crc = ~seed;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}
