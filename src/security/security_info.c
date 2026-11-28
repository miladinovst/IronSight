#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>

#include "ironsight/hw_lowlevel.h"

typedef struct TpmDeviceInfoCompat {
    UINT32 structVersion;
    UINT32 tpmVersion;
    UINT32 tpmInterfaceType;
    UINT32 tpmImpRevision;
} TpmDeviceInfoCompat;

typedef UINT32 (WINAPI *PfnTbsiGetDeviceInfo)(UINT32 size, void* info);

IsStatus is_query_security_posture(IsSecurityPosture* out) {
    if (!out) return IS_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    strcpy(out->tpm_version, "Not Detected");

    /* UEFI vs Legacy BIOS */
    FIRMWARE_TYPE fw = FirmwareTypeUnknown;
    if (GetFirmwareType(&fw)) {
        out->uefi_boot = (fw == FirmwareTypeUefi);
    }

    /* Secure Boot via registry */
    HKEY hk = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
            "SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD val = 0, sz = sizeof(val);
        if (RegQueryValueExA(hk, "UEFISecureBootEnabled", NULL, NULL, (LPBYTE)&val, &sz) == ERROR_SUCCESS) {
            out->secure_boot_enabled = (val == 1);
        }
        RegCloseKey(hk);
    }

    /* VBS / HVCI via registry */
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
            "SYSTEM\\CurrentControlSet\\Control\\DeviceGuard", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD val = 0, sz = sizeof(val);
        if (RegQueryValueExA(hk, "EnableVirtualizationBasedSecurity", NULL, NULL, (LPBYTE)&val, &sz) == ERROR_SUCCESS) {
            out->vbs_enabled = (val == 1);
        }
        RegCloseKey(hk);
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
            "SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity",
            0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD val = 0, sz = sizeof(val);
        if (RegQueryValueExA(hk, "Enabled", NULL, NULL, (LPBYTE)&val, &sz) == ERROR_SUCCESS) {
            out->hvci_enabled = (val == 1);
        }
        RegCloseKey(hk);
    }

    /* TPM detection via tbs.dll (dynamic safe load from System32) */
    HMODULE hTbs = LoadLibraryExW(L"tbs.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hTbs) {
        PfnTbsiGetDeviceInfo pGetInfo = (PfnTbsiGetDeviceInfo)GetProcAddress(hTbs, "Tbsi_GetDeviceInfo");
        if (pGetInfo) {
            TpmDeviceInfoCompat tdi;
            memset(&tdi, 0, sizeof(tdi));
            if (pGetInfo(sizeof(tdi), &tdi) == 0) {
                out->tpm_present = true;
                if (tdi.tpmVersion == 2) {
                    strcpy(out->tpm_version, "TPM 2.0");
                } else if (tdi.tpmVersion == 1) {
                    strcpy(out->tpm_version, "TPM 1.2");
                } else {
                    snprintf(out->tpm_version, sizeof(out->tpm_version), "TPM v%u", tdi.tpmVersion);
                }
            }
        }
        FreeLibrary(hTbs);
    }

    /* Elevation status */
    HANDLE hTok = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hTok)) {
        TOKEN_ELEVATION elev;
        DWORD ret_len = 0;
        if (GetTokenInformation(hTok, TokenElevation, &elev, sizeof(elev), &ret_len)) {
            out->is_elevated = (elev.TokenIsElevated != 0);
        }
        CloseHandle(hTok);
    }

    /* Optional signed IronSight driver probe (read-only) */
    HANDLE hDrv = CreateFileW(L"\\\\.\\IronSightDrv", 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    if (hDrv != INVALID_HANDLE_VALUE) {
        out->kernel_driver_loaded = true;
        CloseHandle(hDrv);
    }

    return IS_OK;
}

IsStatus is_sha256_bytes(const uint8_t* data, size_t len, uint8_t out_hash[32]) {
    if (!out_hash || (!data && len > 0)) return IS_ERR_INVALID_ARG;

    BCRYPT_ALG_HANDLE hAlg = NULL;
    BCRYPT_HASH_HANDLE hHash = NULL;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (st < 0) return IS_ERR_INTERNAL;

    st = BCryptCreateHash(hAlg, &hHash, NULL, 0, NULL, 0, 0);
    if (st < 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return IS_ERR_INTERNAL;
    }

    if (len > 0) {
        st = BCryptHashData(hHash, (PUCHAR)data, (ULONG)len, 0);
    }
    if (st >= 0) {
        st = BCryptFinishHash(hHash, out_hash, 32, 0);
    }

    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return (st >= 0) ? IS_OK : IS_ERR_INTERNAL;
}

void is_sha256_to_hex(const uint8_t hash[32], char out_hex[65]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out_hex[i * 2 + 0] = hex[(hash[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hex[hash[i] & 0xF];
    }
    out_hex[64] = '\0';
}
