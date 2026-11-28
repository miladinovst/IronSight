#define _GNU_SOURCE
#include "ironsight/hw_lowlevel.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif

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

static void copy_str_safe(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    trim_inplace(dst);
}

static bool read_sysfs_line(const char* path, char* out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    FILE* f = fopen(path, "r");
    if (!f) return false;
    bool ok = (fgets(out, (int)cap, f) != NULL);
    fclose(f);
    if (ok) trim_inplace(out);
    return ok && out[0] != '\0';
}

static void decode_codename(IsCpuIdentity* out) {
    if (out->is_amd) {
        if (out->family == 0x17) {
            copy_str_safe(out->codename, sizeof(out->codename), out->model <= 0x1F ? "Zen / Zen+" : "Zen 2");
            copy_str_safe(out->process_node, sizeof(out->process_node), out->model <= 0x1F ? "14nm / 12nm" : "7nm TSMC");
        } else if (out->family == 0x19) {
            bool z3 = (out->model == 0x21 || out->model == 0x50 || out->model == 0x01 || out->model == 0x08);
            copy_str_safe(out->codename, sizeof(out->codename), z3 ? "Zen 3 (Vermeer / Milan)" : "Zen 4 (Raphael / Genoa)");
            copy_str_safe(out->process_node, sizeof(out->process_node), z3 ? "7nm TSMC" : "5nm / 4nm TSMC");
        } else if (out->family == 0x1A) {
            copy_str_safe(out->codename, sizeof(out->codename), "Zen 5 (Granite Ridge / Turin)");
            copy_str_safe(out->process_node, sizeof(out->process_node), "4nm TSMC");
        } else {
            copy_str_safe(out->codename, sizeof(out->codename), "AMD x86-64");
            copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
        }
    } else if (out->is_intel) {
        if (out->family == 6) {
            switch (out->model) {
                case 0x97: case 0x9A: copy_str_safe(out->codename, sizeof(out->codename), "Alder Lake"); copy_str_safe(out->process_node, sizeof(out->process_node), "Intel 7"); break;
                case 0xB7: case 0xBA: case 0xBF: copy_str_safe(out->codename, sizeof(out->codename), "Raptor Lake"); copy_str_safe(out->process_node, sizeof(out->process_node), "Intel 7"); break;
                case 0xAA: case 0xAC: copy_str_safe(out->codename, sizeof(out->codename), "Meteor Lake"); copy_str_safe(out->process_node, sizeof(out->process_node), "Intel 4"); break;
                case 0xC5: case 0xC6: copy_str_safe(out->codename, sizeof(out->codename), "Arrow Lake"); copy_str_safe(out->process_node, sizeof(out->process_node), "TSMC N3B"); break;
                default: copy_str_safe(out->codename, sizeof(out->codename), "Intel Core / Xeon"); copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown"); break;
            }
        } else {
            copy_str_safe(out->codename, sizeof(out->codename), "Intel x86-64");
            copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
        }
    } else {
        copy_str_safe(out->codename, sizeof(out->codename), "Linux Processor");
        copy_str_safe(out->process_node, sizeof(out->process_node), "Unknown");
    }
}

IsStatus is_query_cpu_identity(IsCpuIdentity* out) {
    if (!out) return IS_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));

#if defined(__x86_64__)
    copy_str_safe(out->architecture, sizeof(out->architecture), "x86-64");
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (__get_cpuid(0, &eax, &ebx, &ecx, &edx)) {
        unsigned int max_leaf = eax;
        memcpy(out->vendor + 0, &ebx, 4);
        memcpy(out->vendor + 4, &edx, 4);
        memcpy(out->vendor + 8, &ecx, 4);
        out->vendor[12] = '\0';
        out->is_intel = (strcmp(out->vendor, "GenuineIntel") == 0);
        out->is_amd = (strcmp(out->vendor, "AuthenticAMD") == 0);

        if (max_leaf >= 1 && __get_cpuid(1, &eax, &ebx, &ecx, &edx)) {
            uint32_t bf = (eax >> 8) & 0xF, bm = (eax >> 4) & 0xF;
            uint32_t ef = (eax >> 20) & 0xFF, em = (eax >> 16) & 0xF;
            out->stepping = eax & 0xF;
            out->family = (bf == 0xF) ? (bf + ef) : bf;
            out->model = (bf == 6 || bf == 0xF) ? ((em << 4) + bm) : bm;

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
            __cpuid_count(7, 0, eax, ebx, ecx, edx);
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
        if (max_leaf >= 0x16 && __get_cpuid(0x16, &eax, &ebx, &ecx, &edx)) {
            if (eax > 0 && eax < 10000) out->base_mhz = eax;
            if (ebx > 0 && ebx < 10000) out->max_mhz = ebx;
        }
    }
    unsigned int max_ext = __get_cpuid_max(0x80000000u, NULL);
    if (max_ext >= 0x80000001u && __get_cpuid(0x80000001u, &eax, &ebx, &ecx, &edx)) {
        out->features.svm = (ecx & (1u << 2)) != 0;
    }
    if (max_ext >= 0x80000004u) {
        char brand[49] = {0};
        unsigned int* p = (unsigned int*)brand;
        __get_cpuid(0x80000002u, &p[0], &p[1], &p[2], &p[3]);
        __get_cpuid(0x80000003u, &p[4], &p[5], &p[6], &p[7]);
        __get_cpuid(0x80000004u, &p[8], &p[9], &p[10], &p[11]);
        copy_str_safe(out->brand, sizeof(out->brand), brand);
    }
#elif defined(__aarch64__)
    copy_str_safe(out->architecture, sizeof(out->architecture), "ARM64");
    copy_str_safe(out->vendor, sizeof(out->vendor), "ARM");
    copy_str_safe(out->brand, sizeof(out->brand), "ARM64 Processor");
#else
    copy_str_safe(out->architecture, sizeof(out->architecture), "POSIX");
    copy_str_safe(out->vendor, sizeof(out->vendor), "Generic");
    copy_str_safe(out->brand, sizeof(out->brand), "Linux Processor");
#endif

    decode_codename(out);

    long nlog = sysconf(_SC_NPROCESSORS_ONLN);
    out->logical_processors = (nlog > 0) ? (uint32_t)nlog : 1u;

    /* Read physical cores & base frequency from /proc/cpuinfo & sysfs */
    FILE* f = fopen("/proc/cpuinfo", "r");
    if (f) {
        char line[256];
        uint32_t cores_field = 0;
        double mhz_field = 0.0;
        while (fgets(line, sizeof(line), f)) {
            if (out->brand[0] == '\0' && strncmp(line, "model name", 10) == 0) {
                char* colon = strchr(line, ':');
                if (colon) copy_str_safe(out->brand, sizeof(out->brand), colon + 1);
            } else if (cores_field == 0 && strncmp(line, "cpu cores", 9) == 0) {
                char* colon = strchr(line, ':');
                if (colon) cores_field = (uint32_t)atoi(colon + 1);
            } else if (mhz_field == 0.0 && strncmp(line, "cpu MHz", 7) == 0) {
                char* colon = strchr(line, ':');
                if (colon) mhz_field = atof(colon + 1);
            }
        }
        fclose(f);
        if (cores_field > 0) out->physical_cores = cores_field;
        if (out->base_mhz == 0 && mhz_field > 100.0) out->base_mhz = (uint32_t)mhz_field;
    }
    if (out->physical_cores == 0) out->physical_cores = out->logical_processors;
    out->performance_cores = out->physical_cores;

    /* Sysfs cache hierarchy on cpu0 */
    for (int idx = 0; idx < 8 && out->cache_count < IS_MAX_CACHES; ++idx) {
        char p_lvl[96], p_type[96], p_sz[96], p_ways[96], p_line[96];
        char v_lvl[32], v_type[32], v_sz[32], v_ways[32], v_line[32];
        snprintf(p_lvl, sizeof(p_lvl), "/sys/devices/system/cpu/cpu0/cache/index%d/level", idx);
        snprintf(p_type, sizeof(p_type), "/sys/devices/system/cpu/cpu0/cache/index%d/type", idx);
        snprintf(p_sz, sizeof(p_sz), "/sys/devices/system/cpu/cpu0/cache/index%d/size", idx);
        snprintf(p_ways, sizeof(p_ways), "/sys/devices/system/cpu/cpu0/cache/index%d/ways_of_associativity", idx);
        snprintf(p_line, sizeof(p_line), "/sys/devices/system/cpu/cpu0/cache/index%d/coherency_line_size", idx);
        if (!read_sysfs_line(p_lvl, v_lvl, sizeof(v_lvl)) || !read_sysfs_line(p_sz, v_sz, sizeof(v_sz))) break;

        IsCacheInfo* c = &out->caches[out->cache_count++];
        c->level = (uint8_t)atoi(v_lvl);
        c->type = 3;
        if (read_sysfs_line(p_type, v_type, sizeof(v_type))) {
            if (strcmp(v_type, "Data") == 0) c->type = 1;
            else if (strcmp(v_type, "Instruction") == 0) c->type = 2;
        }
        uint32_t sz_val = (uint32_t)atoi(v_sz);
        if (strchr(v_sz, 'M') != NULL) sz_val *= 1024u;
        c->size_kb = sz_val;
        c->ways = read_sysfs_line(p_ways, v_ways, sizeof(v_ways)) ? (uint32_t)atoi(v_ways) : 0;
        c->line_size = read_sysfs_line(p_line, v_line, sizeof(v_line)) ? (uint32_t)atoi(v_line) : 64;
        c->instance_count = (c->level == 3) ? 1u : out->physical_cores;
    }

    /* Count NUMA nodes */
    DIR* nd = opendir("/sys/devices/system/node");
    if (nd) {
        struct dirent* ent;
        while ((ent = readdir(nd)) != NULL) {
            if (strncmp(ent->d_name, "node", 4) == 0 && isdigit((unsigned char)ent->d_name[4])) {
                out->numa_nodes++;
            }
        }
        closedir(nd);
    }
    if (out->numa_nodes == 0) out->numa_nodes = 1;
    out->ccd_or_l3_groups = 1;

    return IS_OK;
}

IsStatus is_query_smbios_info(IsSmbiosInfo* out) {
    if (!out) return IS_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));

    bool any = false;
    any |= read_sysfs_line("/sys/class/dmi/id/bios_vendor", out->bios_vendor, sizeof(out->bios_vendor));
    any |= read_sysfs_line("/sys/class/dmi/id/bios_version", out->bios_version, sizeof(out->bios_version));
    any |= read_sysfs_line("/sys/class/dmi/id/bios_date", out->bios_release_date, sizeof(out->bios_release_date));
    any |= read_sysfs_line("/sys/class/dmi/id/sys_vendor", out->sys_manufacturer, sizeof(out->sys_manufacturer));
    any |= read_sysfs_line("/sys/class/dmi/id/product_name", out->sys_product, sizeof(out->sys_product));
    any |= read_sysfs_line("/sys/class/dmi/id/product_version", out->sys_version, sizeof(out->sys_version));
    any |= read_sysfs_line("/sys/class/dmi/id/board_vendor", out->board_manufacturer, sizeof(out->board_manufacturer));
    any |= read_sysfs_line("/sys/class/dmi/id/board_name", out->board_product, sizeof(out->board_product));
    any |= read_sysfs_line("/sys/class/dmi/id/board_version", out->board_version, sizeof(out->board_version));
    read_sysfs_line("/sys/class/dmi/id/board_serial", out->board_serial, sizeof(out->board_serial));
    read_sysfs_line("/sys/class/dmi/id/chassis_vendor", out->chassis_manufacturer, sizeof(out->chassis_manufacturer));

    char ct_buf[16] = {0};
    if (read_sysfs_line("/sys/class/dmi/id/chassis_type", ct_buf, sizeof(ct_buf))) {
        int ct = atoi(ct_buf);
        if (ct == 3 || ct == 6 || ct == 7) copy_str_safe(out->chassis_type, sizeof(out->chassis_type), "Desktop / Tower");
        else if (ct == 9 || ct == 10 || ct == 14) copy_str_safe(out->chassis_type, sizeof(out->chassis_type), "Laptop / Notebook");
        else if (ct == 17 || ct == 23) copy_str_safe(out->chassis_type, sizeof(out->chassis_type), "Server / Rack");
        else copy_str_safe(out->chassis_type, sizeof(out->chassis_type), "Standard Chassis");
    }

    struct stat st;
    out->uefi_supported = (stat("/sys/firmware/efi", &st) == 0);
    out->valid = any;
    return IS_OK;
}

IsStatus is_query_security_posture(IsSecurityPosture* out) {
    if (!out) return IS_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    strcpy(out->tpm_version, "Not Detected");

    struct stat st;
    out->uefi_boot = (stat("/sys/firmware/efi", &st) == 0);
    out->is_elevated = (geteuid() == 0);

    /* Secure Boot via efivars */
    DIR* d = opendir("/sys/firmware/efi/efivars");
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, "SecureBoot-", 11) == 0) {
                char path[320];
                snprintf(path, sizeof(path), "/sys/firmware/efi/efivars/%s", ent->d_name);
                FILE* f = fopen(path, "rb");
                if (f) {
                    unsigned char b[5] = {0};
                    if (fread(b, 1, 5, f) == 5 && b[4] == 1) out->secure_boot_enabled = true;
                    fclose(f);
                }
                break;
            }
        }
        closedir(d);
    }

    /* TPM detection via /sys/class/tpm/tpm0 */
    char tpm_maj[16] = {0};
    if (read_sysfs_line("/sys/class/tpm/tpm0/tpm_version_major", tpm_maj, sizeof(tpm_maj))) {
        out->tpm_present = true;
        if (strcmp(tpm_maj, "2") == 0) strcpy(out->tpm_version, "TPM 2.0");
        else if (strcmp(tpm_maj, "1") == 0) strcpy(out->tpm_version, "TPM 1.2");
        else snprintf(out->tpm_version, sizeof(out->tpm_version), "TPM v%s", tpm_maj);
    } else if (stat("/dev/tpmrm0", &st) == 0 || stat("/dev/tpm0", &st) == 0) {
        out->tpm_present = true;
        strcpy(out->tpm_version, "TPM 2.0");
    }

    return IS_OK;
}

uint64_t is_monotonic_time_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000LL);
}

uint64_t is_wall_time_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000LL);
}

bool is_constant_time_equal(const void* a, const void* b, size_t len) {
    if (!a || !b) return false;
    const volatile uint8_t* pa = (const volatile uint8_t*)a;
    const volatile uint8_t* pb = (const volatile uint8_t*)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(pa[i] ^ pb[i]);
    return diff == 0;
}

uint32_t is_crc32(const uint8_t* data, size_t len, uint32_t seed) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    uint32_t crc = ~seed;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

/* Standard FIPS 180-4 SHA-256 for zero-dependency Linux builds */
static uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

IsStatus is_sha256_bytes(const uint8_t* data, size_t len, uint8_t out_hash[32]) {
    if (!out_hash || (!data && len > 0)) return IS_ERR_INVALID_ARG;
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };

    uint64_t bit_len = (uint64_t)len * 8ULL;
    size_t padded_len = ((len + 9 + 63) / 64) * 64;
    uint8_t* buf = (uint8_t*)calloc(1, padded_len);
    if (!buf) return IS_ERR_OUT_OF_MEMORY;
    if (len > 0) memcpy(buf, data, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; ++i) buf[padded_len - 1 - i] = (uint8_t)(bit_len >> (i * 8));

    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)buf[off + i*4] << 24) | ((uint32_t)buf[off + i*4 + 1] << 16) |
                   ((uint32_t)buf[off + i*4 + 2] << 8) | (uint32_t)buf[off + i*4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4], f=h[5], g=h[6], hh=h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    free(buf);
    for (int i = 0; i < 8; ++i) {
        out_hash[i*4+0] = (uint8_t)(h[i] >> 24);
        out_hash[i*4+1] = (uint8_t)(h[i] >> 16);
        out_hash[i*4+2] = (uint8_t)(h[i] >> 8);
        out_hash[i*4+3] = (uint8_t)(h[i]);
    }
    return IS_OK;
}

void is_sha256_to_hex(const uint8_t hash[32], char out_hex[65]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out_hex[i * 2 + 0] = hex[(hash[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hex[hash[i] & 0xF];
    }
    out_hex[64] = '\0';
}
