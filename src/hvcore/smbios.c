// ============================================================================
// smbios.c — SMBIOS discovery + shadow-table spoofing
//
// Discovery: passive scan of 0xE0000-0xFFFFF for _SM3_/_SM_ anchors,
// validation by EPS checksum, walk of the DMI table emitting items.
//
// Spoofing: builds a shadow SMBIOS table with profile strings and registers
// the region with the AMD NPT shadow engine (EPT shadow is also called if
// the EPT module is present, but the current build only links NPT shadow).
// ============================================================================
#include <ntddk.h>
#include "hardware_identity.h"
#include "smbios.h"
#include "npt_shadow.h"

static VOID SmbiosRemoveIntercept(VOID);

#define SMBIOS_SCAN_BASE    0xE0000
#define SMBIOS_SCAN_SIZE    0x20000     // 0xE0000..0xFFFFF (128KB)
#define SMBIOS_MAX_STRUCTS  512         // defensive walk cap
#define SMBIOS_MAX_TABLE    0x10000     // DMI table > 64KB = suspicious EPS

static BOOLEAN SmbiosChecksumOk(const UINT8* p, UINT32 len)
{
    UINT8 sum = 0;
    for (UINT32 i = 0; i < len; i++)
        sum += p[i];
    return sum == 0;
}

static VOID SmbiosEmit(PHV_SMBIOS_INFO info, UINT32 type, UINT32 field,
                       UINT32 instance, UINT64 gpa, const UINT8* val,
                       UINT32 len)
{
    if (info->ItemCount >= HV_SMBIOS_MAX_ITEMS || !len)
        return;
    if (len > HV_SMBIOS_ITEM_VALUE_MAX)
        len = HV_SMBIOS_ITEM_VALUE_MAX;
    PHV_SMBIOS_ITEM it = &info->Items[info->ItemCount++];
    it->StructType = type;
    it->Field      = field;
    it->Instance   = instance;
    it->Gpa        = gpa;
    it->Length     = len;
    RtlCopyMemory(it->Value, val, len);
}

static VOID SmbiosEmitStrField(PHV_SMBIOS_INFO info, UINT32 type, UINT32 field,
                               UINT32 instance, const UINT8* st, UINT32 hlen,
                               UINT32 fieldOff, UINT64 structGpa, UINT32 rem)
{
    if (fieldOff >= hlen)
        return;
    UINT8 idx = st[fieldOff];
    if (!idx)
        return;

    const UINT8* strBase = st + hlen;
    UINT32 strMax = (hlen < rem) ? rem - hlen : 0;
    UINT32 p = 0;
    UINT8  cur = 1;
    while (p < strMax) {
        UINT32 slen = 0;
        while (p + slen < strMax && strBase[p + slen])
            slen++;
        if (!slen)
            return;
        if (p + slen >= strMax)
            return;
        if (cur == idx) {
            SmbiosEmit(info, type, field, instance,
                       structGpa + hlen + p, strBase + p, slen);
            return;
        }
        p += slen + 1;
        cur++;
    }
}

static VOID SmbiosParseTable(const UINT8* tb, UINT32 len, UINT64 tableGpa,
                             UINT32 maxStructs, PHV_SMBIOS_INFO info)
{
    UINT32 pos = 0, n = 0;
    UINT32 inst[256];
    RtlZeroMemory(inst, sizeof(inst));

    while (pos + 4 <= len && n < maxStructs && n < SMBIOS_MAX_STRUCTS) {
        UINT32 type = tb[pos];
        UINT32 hlen = tb[pos + 1];
        if (hlen < 4 || pos + hlen > len)
            break;

        UINT32 p = pos + hlen, end = 0;
        for (;;) {
            if (p >= len) break;
            if (tb[p] == 0) { end = p + 1; break; }
            while (p < len && tb[p]) p++;
            if (p >= len) break;
            p++;
        }
        if (!end || end > len)
            break;

        if (type == 127) {
            n++;
            break;
        }

        UINT32 in = inst[type & 0xFF]++;
        UINT64 structGpa = tableGpa + pos;
        const UINT8* st = tb + pos;
        UINT32 rem = len - pos;

        switch (type) {
        case 0:  // BIOS Information
            SmbiosEmitStrField(info, 0, HV_SMBIOS_FIELD_VENDOR,  in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 0, HV_SMBIOS_FIELD_VERSION, in, st, hlen, 0x05, structGpa, rem);
            break;
        case 1:  // System Information
            SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_MANUF,   in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_PRODUCT, in, st, hlen, 0x05, structGpa, rem);
            SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_SERIAL,  in, st, hlen, 0x07, structGpa, rem);
            if (hlen >= 0x18)
                SmbiosEmit(info, 1, HV_SMBIOS_FIELD_UUID, in,
                           structGpa + 0x08, st + 0x08, 16);
            if (hlen > 0x19)
                SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_SKU, in, st, hlen, 0x19, structGpa, rem);
            if (hlen > 0x1A)
                SmbiosEmitStrField(info, 1, HV_SMBIOS_FIELD_FAMILY, in, st, hlen, 0x1A, structGpa, rem);
            break;
        case 2:  // Baseboard Information
            SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_MANUF,   in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_PRODUCT, in, st, hlen, 0x05, structGpa, rem);
            SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_SERIAL,  in, st, hlen, 0x07, structGpa, rem);
            if (hlen > 0x08)
                SmbiosEmitStrField(info, 2, HV_SMBIOS_FIELD_ASSETTAG, in, st, hlen, 0x08, structGpa, rem);
            break;
        case 3:  // Chassis Information
            SmbiosEmitStrField(info, 3, HV_SMBIOS_FIELD_MANUF,   in, st, hlen, 0x04, structGpa, rem);
            SmbiosEmitStrField(info, 3, HV_SMBIOS_FIELD_SERIAL,  in, st, hlen, 0x06, structGpa, rem);
            if (hlen > 0x07)
                SmbiosEmitStrField(info, 3, HV_SMBIOS_FIELD_ASSETTAG, in, st, hlen, 0x07, structGpa, rem);
            break;
        }
        n++;
        pos = end;
    }
    info->StructCount = n;
}

NTSTATUS HicSmbiosDiscover(PHV_SMBIOS_INFO out)
{
    if (!out)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(out, sizeof(*out));

    PHYSICAL_ADDRESS base;
    base.QuadPart = SMBIOS_SCAN_BASE;
    UINT8* rom = (UINT8*)MmMapIoSpace(base, SMBIOS_SCAN_SIZE, MmNonCached);
    if (!rom)
        return STATUS_INSUFFICIENT_RESOURCES;

    NTSTATUS st = STATUS_NOT_FOUND;
    for (UINT32 off = 0; off + 0x20 <= SMBIOS_SCAN_SIZE; off += 16) {
        const UINT8* eps = rom + off;

        if (eps[0] == '_' && eps[1] == 'S' && eps[2] == 'M' &&
            eps[3] == '3' && eps[4] == '_') {
            UINT32 elen = eps[6];
            if (elen >= 0x18 && off + elen <= SMBIOS_SCAN_SIZE &&
                SmbiosChecksumOk(eps, elen)) {
                out->Version     = 3;
                out->AnchorGpa   = SMBIOS_SCAN_BASE + off;
                out->TableLength = *(const UINT32*)(eps + 0x0C);
                out->TableGpa    = *(const UINT64*)(eps + 0x10);
                st = STATUS_SUCCESS;
                break;
            }
        }

        if (eps[0] == '_' && eps[1] == 'S' && eps[2] == 'M' && eps[3] == '_') {
            UINT32 elen = eps[5];
            if (elen >= 0x1F && off + elen <= SMBIOS_SCAN_SIZE &&
                SmbiosChecksumOk(eps, elen) &&
                eps[0x10] == '_' && eps[0x11] == 'D' && eps[0x12] == 'M' &&
                eps[0x13] == 'I' && eps[0x14] == '_') {
                out->Version     = 2;
                out->AnchorGpa   = SMBIOS_SCAN_BASE + off;
                out->TableLength = *(const UINT16*)(eps + 0x16);
                out->TableGpa    = *(const UINT32*)(eps + 0x18);
                out->StructCount = *(const UINT16*)(eps + 0x1C);
                st = STATUS_SUCCESS;
                break;
            }
        }
    }
    MmUnmapIoSpace(rom, SMBIOS_SCAN_SIZE);
    if (!NT_SUCCESS(st))
        return st;

    if (!out->TableLength || out->TableLength > SMBIOS_MAX_TABLE ||
        out->TableGpa < 0x1000 || out->TableGpa > (64ULL << 30))
        return STATUS_NOT_FOUND;

    PHYSICAL_ADDRESS tpa;
    tpa.QuadPart = out->TableGpa;
    UINT8* tb = (UINT8*)MmMapIoSpace(tpa, out->TableLength, MmNonCached);
    if (!tb)
        return STATUS_INSUFFICIENT_RESOURCES;

    UINT32 epsStructs = out->StructCount;
    UINT32 maxS = (out->Version == 2 && epsStructs)
                ? epsStructs : SMBIOS_MAX_STRUCTS;
    SmbiosParseTable(tb, out->TableLength, out->TableGpa, maxS, out);
    if (out->Version == 2)
        out->StructCount = epsStructs;

    MmUnmapIoSpace(tb, out->TableLength);
    return STATUS_SUCCESS;
}

// ============================================================================
// Shadow table construction helpers
// ============================================================================

// Return a pointer to string number 'idx' (1-based) inside the string-set,
// or NULL if the index is out of range.  '*outLen' receives the byte length
// of the string slot (number of bytes until the next NUL).
static UINT8* SmbiosGetStringPtr(UINT8* shadow, UINT32 tableLen,
                                  const UINT8* st, UINT32 hlen,
                                  UINT8 idx, UINT32* outLen)
{
    if (!idx || !outLen)
        return NULL;

    UINT32 offset = (UINT32)(st - shadow);
    if (offset + hlen > tableLen)
        return NULL;

    UINT8* s = (UINT8*)st + hlen;
    UINT8 cur = 1;
    while ((UINT32)(s - shadow) < tableLen) {
        if (*s == 0)
            return NULL; // double-NUL terminator reached before idx
        if (cur == idx) {
            UINT32 slen = 0;
            while ((UINT32)(s + slen - shadow) < tableLen && s[slen])
                slen++;
            *outLen = slen;
            return s;
        }
        while ((UINT32)(s - shadow) < tableLen && *s)
            s++;
        if ((UINT32)(s - shadow) >= tableLen)
            return NULL;
        s++; // skip NUL between strings
        cur++;
    }
    return NULL;
}

static UINT32 SmbiosStrLenA(const CHAR* s)
{
    UINT32 n = 0;
    while (s && s[n])
        n++;
    return n;
}

// Replace string number 'idx' (1-based) inside the string-set with 'replacement'.
// The replacement is truncated or zero-padded to fit the original string length.
static VOID SmbiosPatchStringInPlace(UINT8* shadow, UINT32 tableLen,
                                      const UINT8* st, UINT32 hlen,
                                      UINT32 fieldOff, const CHAR* replacement)
{
    if (fieldOff >= hlen || !replacement)
        return;
    UINT8 idx = st[fieldOff];
    if (!idx)
        return;

    UINT32 slen = 0;
    UINT8* s = SmbiosGetStringPtr(shadow, tableLen, st, hlen, idx, &slen);
    if (!s || !slen)
        return;

    UINT32 replLen = SmbiosStrLenA(replacement);
    if (replLen > slen)
        replLen = slen;
    RtlCopyMemory(s, replacement, replLen);
    for (UINT32 i = replLen; i < slen; i++)
        s[i] = 0;
}

static VOID SmbiosPatchType1(UINT8* shadow, UINT32 tableLen,
                              const UINT8* st, UINT32 hlen,
                              PHIC_HARDWARE_PROFILE profile)
{
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x04, profile->SmbiosSystemManufacturer);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x05, profile->SmbiosSystemProductName);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x07, "To be filled by O.E.M.");
    if (hlen > 0x19)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x19, "To be filled by O.E.M.");
    if (hlen > 0x1A)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x1A, profile->SmbiosSystemProductName);
    // UUID patch (optional): keep original for now to avoid breaking boot checks
    UNREFERENCED_PARAMETER(profile);
}

static VOID SmbiosPatchType2(UINT8* shadow, UINT32 tableLen,
                              const UINT8* st, UINT32 hlen,
                              PHIC_HARDWARE_PROFILE profile)
{
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x04, profile->SmbiosBoardManufacturer);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x05, profile->SmbiosBoardProduct);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x07, "To be filled by O.E.M.");
    if (hlen > 0x08)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x08, "To be filled by O.E.M.");
}

static VOID SmbiosPatchType3(UINT8* shadow, UINT32 tableLen,
                              const UINT8* st, UINT32 hlen,
                              PHIC_HARDWARE_PROFILE profile)
{
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x04, profile->SmbiosChassisManufacturer);
    SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x06, "To be filled by O.E.M.");
    if (hlen > 0x07)
        SmbiosPatchStringInPlace(shadow, tableLen, st, hlen, 0x07, "To be filled by O.E.M.");
}

// Build a raw (headerless) spoofed SMBIOS table using the supplied profile.
// Caller must free *outTable with SmbiosFreeRawTable().
NTSTATUS SmbiosBuildRawTable(PHIC_HARDWARE_PROFILE profile,
                              PUINT8* outTable,
                              PUINT32 outLength)
{
    if (!profile || !outTable || !outLength)
        return STATUS_INVALID_PARAMETER;

    HV_SMBIOS_INFO info;
    NTSTATUS status = HicSmbiosDiscover(&info);
    if (!NT_SUCCESS(status))
        return status;
    if (!info.TableLength || !info.TableGpa)
        return STATUS_NOT_FOUND;

    PHYSICAL_ADDRESS tpa;
    tpa.QuadPart = info.TableGpa;
    UINT8* original = (UINT8*)MmMapIoSpace(tpa, info.TableLength, MmNonCached);
    if (!original)
        return STATUS_INSUFFICIENT_RESOURCES;

    UINT8* table = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           info.TableLength,
                                           'MBS ');
    if (!table) {
        MmUnmapIoSpace(original, info.TableLength);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(table, original, info.TableLength);
    MmUnmapIoSpace(original, info.TableLength);

    // Walk table and patch Type 1/2/3 string fields
    UINT32 pos = 0;
    while (pos + 4 <= info.TableLength) {
        UINT32 type = table[pos];
        UINT32 hlen = table[pos + 1];
        if (hlen < 4 || pos + hlen > info.TableLength)
            break;

        UINT32 p = pos + hlen;
        UINT32 end = 0;
        while (p + 1 < info.TableLength) {
            if (table[p] == 0) {
                if (table[p + 1] == 0) {
                    end = p + 2;
                    break;
                }
                // empty string slot: skip the 0x00 and look at the next char
                p++;
                continue;
            }
            while (p < info.TableLength && table[p] != 0)
                p++;
            // loop top will inspect this NUL (terminator or empty slot)
        }
        if (end == 0 || end > info.TableLength)
            break;

        UINT8* st = table + pos;
        switch (type) {
        case 1: SmbiosPatchType1(table, info.TableLength, st, hlen, profile); break;
        case 2: SmbiosPatchType2(table, info.TableLength, st, hlen, profile); break;
        case 3: SmbiosPatchType3(table, info.TableLength, st, hlen, profile); break;
        }

        if (type == 127)
            break;
        pos = end;
    }

    *outTable = table;
    *outLength = info.TableLength;
    return STATUS_SUCCESS;
}

VOID SmbiosFreeRawTable(PUINT8 table)
{
    if (table)
        ExFreePoolWithTag(table, 'MBS ');
}

static NTSTATUS SmbiosBuildShadowTable(PHV_SMBIOS_INFO info,
                                        PHIC_HARDWARE_PROFILE profile,
                                        PUINT8* outShadow,
                                        PUINT32 outPages)
{
    if (!info || !profile || !outShadow || !outPages)
        return STATUS_INVALID_PARAMETER;
    if (!info->TableLength || !info->TableGpa)
        return STATUS_NOT_FOUND;

    PUINT8 raw = NULL;
    UINT32 rawLen = 0;
    NTSTATUS status = SmbiosBuildRawTable(profile, &raw, &rawLen);
    if (!NT_SUCCESS(status))
        return status;
    if (rawLen != info->TableLength) {
        SmbiosFreeRawTable(raw);
        return STATUS_DATA_ERROR;
    }

    UINT32 pages = (info->TableLength + PAGE_SIZE - 1) / PAGE_SIZE;
    UINT32 allocSize = pages * PAGE_SIZE;
    UINT8* shadow = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED, allocSize, 'MBS ');
    if (!shadow) {
        SmbiosFreeRawTable(raw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(shadow, allocSize);
    RtlCopyMemory(shadow, raw, info->TableLength);
    SmbiosFreeRawTable(raw);

    *outShadow = shadow;
    *outPages  = pages;
    return STATUS_SUCCESS;
}

// ============================================================================
// Public spoofing API
// ============================================================================
NTSTATUS SmbiosInstallInterceptFromProfile(PHIC_HARDWARE_PROFILE profile)
{
    if (!profile)
        return STATUS_INVALID_PARAMETER;

    // Remove any previous intercept first
    SmbiosRemoveIntercept();

    HV_SMBIOS_INFO info;
    NTSTATUS status = HicSmbiosDiscover(&info);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SMBIOS: discovery failed 0x%08X\n", status));
        return status;
    }

    UINT8* shadow = NULL;
    UINT32 pages = 0;
    status = SmbiosBuildShadowTable(&info, profile, &shadow, &pages);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SMBIOS: shadow build failed 0x%08X\n", status));
        return status;
    }

    // Register with NPT shadow (AMD).  Use the full allocation size as the data
    // length so the engine copies the entire spoofed table into the shadow page
    // instead of trying to inject a small decoy payload.
    UINT32 shadowDataLength = pages * PAGE_SIZE;
    status = NptShadowRegisterRegion(
        info.TableGpa,
        pages,
        NPT_SHADOW_TYPE_SMBIOS,
        shadow,
        0,
        shadowDataLength,
        (UINT64)-1,
        1,  // allow read
        0,  // deny write
        0   // deny exec
    );

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SMBIOS: NptShadowRegisterRegion failed 0x%08X\n", status));
        ExFreePoolWithTag(shadow, 'MBS ');
        return status;
    }

    KdPrint(("HvCore/SMBIOS: intercept installed for GPA 0x%llx (%u pages)\n",
             info.TableGpa, pages));

    ExFreePoolWithTag(shadow, 'MBS ');
    return STATUS_SUCCESS;
}

VOID SmbiosRemoveIntercept(VOID)
{
    // NptShadowUnregisterAll removes every region; finer-grained removal can be
    // added later once we track the registered GPA.
    NptShadowUnregisterAll();
}

NTSTATUS SmbiosSpoofUpdateFromProfile(_In_ const void* profile)
{
    return SmbiosInstallInterceptFromProfile((PHIC_HARDWARE_PROFILE)profile);
}

NTSTATUS SmbiosSpoofInterceptRead(_In_ UINT32 tableType, _Outptr_ void** buffer, _Out_ UINT32* size)
{
    UNREFERENCED_PARAMETER(tableType);
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(size);
    return STATUS_NOT_IMPLEMENTED;
}

// Legacy wrapper kept for header compatibility
NTSTATUS HicSmbiosGlobalInit(VOID)
{
    return STATUS_SUCCESS;
}

VOID HicSmbiosGlobalCleanup(VOID)
{
    SmbiosRemoveIntercept();
}

NTSTATUS HicSmbiosInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE p = HicGetActiveProfile();
    if (!p)
        return STATUS_NOT_FOUND;
    return SmbiosInstallInterceptFromProfile(p);
}

VOID HicSmbiosRemoveIntercept(VOID)
{
    SmbiosRemoveIntercept();
}

NTSTATUS HicSmbiosValidateChecksum(PVOID table, UINT32 length)
{
    if (!table || !length)
        return STATUS_INVALID_PARAMETER;
    return SmbiosChecksumOk((const UINT8*)table, length)
        ? STATUS_SUCCESS : STATUS_DATA_ERROR;
}

NTSTATUS HicSmbiosValidateStructure(PHV_SMBIOS_INFO info)
{
    if (!info || !info->TableLength)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

VOID HicSmbiosGetStatistics(PUINT64 intercepts, PUINT64 failures)
{
    if (intercepts) *intercepts = 0;
    if (failures)   *failures   = 0;
}
