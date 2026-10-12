#include <windows.h>
#include <stdio.h>
#include <stdint.h>

// Minimal NT definitions for physical-memory access
#ifndef _NTDEF_H
#define _NTDEF_H

typedef LONG NTSTATUS;
typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG           Length;
    HANDLE          RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG           Attributes;
    PVOID           SecurityDescriptor;
    PVOID           SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;

#define InitializeObjectAttributes(p, n, a, r, s) { \
    (p)->Length = sizeof(OBJECT_ATTRIBUTES); \
    (p)->RootDirectory = (r); \
    (p)->ObjectName = (n); \
    (p)->Attributes = (a); \
    (p)->SecurityDescriptor = (s); \
    (p)->SecurityQualityOfService = NULL; }

#endif // _NTDEF_H

NTSYSAPI VOID NTAPI RtlInitUnicodeString(PUNICODE_STRING, PCWSTR);

#pragma pack(push, 1)
typedef struct _SMBIOS_STRUCT_HEADER {
    uint8_t  Type;
    uint8_t  Length;
    uint16_t Handle;
} SMBIOS_STRUCT_HEADER;
#pragma pack(pop)

static const uint8_t* GetString(const uint8_t* st, uint32_t hlen, uint8_t idx)
{
    if (!idx) return (const uint8_t*)"";
    const uint8_t* s = st + hlen;
    uint8_t cur = 1;
    while (*s) {
        if (cur == idx) return s;
        while (*s) s++;
        s++;
        cur++;
        if (*s == 0) break;
    }
    return (const uint8_t*)"";
}

static uint8_t SmbiosChecksum(const uint8_t* p, uint32_t len)
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++) sum += p[i];
    return sum;
}

static BOOL MapPhysicalMemory(uint64_t pa, SIZE_T size, HANDLE* hSection,
                              PVOID* base)
{
    NTSTATUS status;
    HANDLE hPhys = NULL;
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    LARGE_INTEGER physAddr;

    RtlInitUnicodeString(&name, L"\\Device\\PhysicalMemory");
    InitializeObjectAttributes(&oa, &name, 0, NULL, NULL);

    typedef NTSTATUS (NTAPI *PFN_ZW_OPEN_SECTION)(
        PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_ZW_OPEN_SECTION ZwOpenSection =
        (PFN_ZW_OPEN_SECTION)GetProcAddress(ntdll, "ZwOpenSection");
    if (!ZwOpenSection) return FALSE;

    status = ZwOpenSection(&hPhys, SECTION_MAP_READ, &oa);
    if (status != 0) {
        fprintf(stderr, "ZwOpenSection failed: 0x%08X\n", (UINT32)status);
        return FALSE;
    }

    typedef NTSTATUS (NTAPI *PFN_ZW_MAP_VIEW_OF_SECTION)(
        HANDLE, HANDLE, PVOID*, ULONG_PTR, SIZE_T, PLARGE_INTEGER,
        PSIZE_T, DWORD, ULONG, ULONG);
    PFN_ZW_MAP_VIEW_OF_SECTION ZwMapViewOfSection =
        (PFN_ZW_MAP_VIEW_OF_SECTION)GetProcAddress(ntdll, "ZwMapViewOfSection");
    if (!ZwMapViewOfSection) {
        CloseHandle(hPhys);
        return FALSE;
    }

    PVOID addr = NULL;
    SIZE_T mappedSize = size;
    physAddr.QuadPart = pa;
    status = ZwMapViewOfSection(hPhys, GetCurrentProcess(), &addr, 0, 0,
                                &physAddr, &mappedSize, 1, 0, PAGE_READONLY);
    if (status != 0) {
        fprintf(stderr, "ZwMapViewOfSection pa=%llX size=%zu failed: 0x%08X\n",
                (unsigned long long)pa, size, (UINT32)status);
        CloseHandle(hPhys);
        return FALSE;
    }

    *hSection = hPhys;
    *base = addr;
    return TRUE;
}

static void UnmapPhysicalMemory(HANDLE hSection, PVOID base, SIZE_T size)
{
    typedef NTSTATUS (NTAPI *PFN_ZW_UNMAP_VIEW_OF_SECTION)(HANDLE, PVOID);
    PFN_ZW_UNMAP_VIEW_OF_SECTION ZwUnmapViewOfSection =
        (PFN_ZW_UNMAP_VIEW_OF_SECTION)GetProcAddress(
            GetModuleHandleW(L"ntdll.dll"), "ZwUnmapViewOfSection");
    (void)size;
    if (ZwUnmapViewOfSection) ZwUnmapViewOfSection(GetCurrentProcess(), base);
    CloseHandle(hSection);
}

static BOOL DiscoverSmbios(uint64_t* tablePa, uint32_t* tableLen)
{
    HANDLE hSection = NULL;
    PVOID base = NULL;
    SIZE_T mapSize = 0x20000;
    uint8_t* scan;

    if (!MapPhysicalMemory(0xE0000, mapSize, &hSection, &base))
        return FALSE;

    scan = (uint8_t*)base;
    for (uint32_t off = 0; off + 0x20 <= mapSize; off += 16) {
        if (scan[off] == '_' && scan[off + 1] == 'S' &&
            scan[off + 2] == 'M' && scan[off + 3] == '3' &&
            scan[off + 4] == '_') {
            const uint8_t* eps = scan + off;
            uint8_t elen = eps[0x05];
            if (elen >= 0x18 && off + elen <= mapSize &&
                SmbiosChecksum(eps, elen) == 0) {
                *tableLen = *(const uint32_t*)(eps + 0x0C);
                *tablePa  = *(const uint64_t*)(eps + 0x10);
                UnmapPhysicalMemory(hSection, base, mapSize);
                return TRUE;
            }
        }
        if (scan[off] == '_' && scan[off + 1] == 'S' &&
            scan[off + 2] == 'M' && scan[off + 3] == '_' &&
            scan[off + 0x10] == '_' && scan[off + 0x11] == 'D' &&
            scan[off + 0x12] == 'M' && scan[off + 0x13] == 'I' &&
            scan[off + 0x14] == '_') {
            const uint8_t* eps = scan + off;
            uint8_t elen = eps[0x05];
            if (elen >= 0x1F && off + elen <= mapSize &&
                SmbiosChecksum(eps, elen) == 0) {
                *tableLen = *(const uint16_t*)(eps + 0x16);
                *tablePa  = *(const uint32_t*)(eps + 0x18);
                UnmapPhysicalMemory(hSection, base, mapSize);
                return TRUE;
            }
        }
    }

    UnmapPhysicalMemory(hSection, base, mapSize);
    return FALSE;
}

static void DumpTable(const uint8_t* table, uint32_t tableLen)
{
    uint32_t pos = 0;
    while (pos + 4 <= tableLen) {
        SMBIOS_STRUCT_HEADER* hdr = (SMBIOS_STRUCT_HEADER*)(table + pos);
        uint8_t type = hdr->Type;
        uint8_t hlen = hdr->Length;
        if (hlen < 4 || pos + hlen > tableLen) break;

        uint32_t p = pos + hlen;
        while (p + 1 < tableLen && !(table[p] == 0 && table[p + 1] == 0)) {
            while (p < tableLen && table[p]) p++;
            if (p >= tableLen) break;
            p++;
        }
        if (p + 1 >= tableLen) break;
        uint32_t end = p + 2;

        const uint8_t* st = table + pos;
        if (type == 1) {
            printf("Type1 Manuf: %s\n", GetString(st, hlen, st[0x04]));
            printf("Type1 Product: %s\n", GetString(st, hlen, st[0x05]));
            printf("Type1 Version: %s\n", GetString(st, hlen, st[0x06]));
            printf("Type1 Serial: %s\n", GetString(st, hlen, st[0x07]));
        } else if (type == 2) {
            printf("Type2 Manuf: %s\n", GetString(st, hlen, st[0x04]));
            printf("Type2 Product: %s\n", GetString(st, hlen, st[0x05]));
            printf("Type2 Version: %s\n", GetString(st, hlen, st[0x06]));
            printf("Type2 Serial: %s\n", GetString(st, hlen, st[0x07]));
        } else if (type == 3) {
            printf("Type3 Manuf: %s\n", GetString(st, hlen, st[0x04]));
            printf("Type3 Version: %s\n", GetString(st, hlen, st[0x05]));
            printf("Type3 Serial: %s\n", GetString(st, hlen, st[0x06]));
        }

        if (type == 127) break;
        pos = end;
    }
}

int main(void)
{
    uint64_t tablePa = 0;
    uint32_t tableLen = 0;
    HANDLE hSection = NULL;
    PVOID base = NULL;

    if (!DiscoverSmbios(&tablePa, &tableLen)) {
        fprintf(stderr, "SMBIOS discovery via physical memory failed\n");
        return 1;
    }

    printf("SMBIOS table PA=0x%llX len=%u\n",
           (unsigned long long)tablePa, tableLen);

    if (!MapPhysicalMemory(tablePa, tableLen, &hSection, &base)) {
        fprintf(stderr, "MapPhysicalMemory table failed\n");
        return 1;
    }

    DumpTable((const uint8_t*)base, tableLen);
    UnmapPhysicalMemory(hSection, base, tableLen);
    return 0;
}
