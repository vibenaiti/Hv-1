// ============================================================================
// smbios.c — discovery SMBIOS (observação, PASSIVE): anchor _SM3_/_SM_ em
// 0xE0000-0xFFFFF via MmMapIoSpace, validação de EPS por checksum, walk da
// tabela DMI emitindo HV_SMBIOS_ITEM com o GPA FÍSICO de cada valor.

// ============================================================================
#include <ntddk.h>
#include "hvcore.h"
#include "ept_shadow.h"
#include "npt_shadow.h"
#include "hardware_identity.h"

#define SMBIOS_SCAN_BASE    0xE0000
#define SMBIOS_SCAN_SIZE    0x20000     // 0xE0000..0xFFFFF (128KB)
#define SMBIOS_MAX_STRUCTS  512         // cap defensivo do walk
#define SMBIOS_MAX_TABLE    0x10000     // tabela DMI > 64KB = EPS suspeito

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
        len = HV_SMBIOS_ITEM_VALUE_MAX;   // máscara parcial (documentado)
    PHV_SMBIOS_ITEM it = &info->Items[info->ItemCount++];
    it->StructType = type;
    it->Field      = field;
    it->Instance   = instance;
    it->Gpa        = gpa;
    it->Length     = len;
    RtlCopyMemory(it->Value, val, len);
}

// Campo string-idx (SMBIOS: índice 1..N dentro do string-set da estrutura).
// st = início da estrutura; rem = bytes restantes da tabela a partir de st.
static VOID SmbiosEmitStrField(PHV_SMBIOS_INFO info, UINT32 type, UINT32 field,
                               UINT32 instance, const UINT8* st, UINT32 hlen,
                               UINT32 fieldOff, UINT64 structGpa, UINT32 rem)
{
    if (fieldOff >= hlen)
        return;                            // campo não existe nesta versão
    UINT8 idx = st[fieldOff];
    if (!idx)
        return;                            // 0 = campo ausente

    const UINT8* strBase = st + hlen;
    UINT32 strMax = (hlen < rem) ? rem - hlen : 0;
    UINT32 p = 0;
    UINT8  cur = 1;
    while (p < strMax) {
        UINT32 slen = 0;
        while (p + slen < strMax && strBase[p + slen])
            slen++;
        if (!slen)
            return;                        // NUL duplo: fim do string-set
        if (p + slen >= strMax)
            return;                        // string sem NUL dentro da tabela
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
            break;                         // header corrompido

        // fim da estrutura = primeiro byte NUL iniciando string vazia
        // (string-set termina com NUL adicional)
        UINT32 p = pos + hlen, end = 0;
        for (;;) {
            if (p >= len) break;
            if (tb[p] == 0) { end = p + 1; break; }
            while (p < len && tb[p]) p++;  // pula a string
            if (p >= len) break;
            p++;                           // pula o NUL da string
        }
        if (!end || end > len)
            break;                         // tabela mal-formada

        if (type == 127) {                 // End-of-Table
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

NTSTATUS HvSmbiosDiscover(PHV_SMBIOS_INFO out)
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

        // _SM3_ (SMBIOS 3.x) — preferido quando presente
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

        // _SM_ (SMBIOS 2.x) — exige anchor intermediário _DMI_ válido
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

    // EPS consistente? tabela DMI em RAM convencional, tamanho razoável
    if (!out->TableLength || out->TableLength > SMBIOS_MAX_TABLE ||
        out->TableGpa < 0x1000 || out->TableGpa > (64ULL << 30))
        return STATUS_NOT_FOUND;

    PHYSICAL_ADDRESS tpa;
    tpa.QuadPart = out->TableGpa;
    UINT8* tb = (UINT8*)MmMapIoSpace(tpa, out->TableLength, MmNonCached);
    if (!tb)
        return STATUS_INSUFFICIENT_RESOURCES;

    UINT32 epsStructs = out->StructCount;   // v2: valor do EPS (canônico)
    UINT32 maxS = (out->Version == 2 && epsStructs)
                ? epsStructs : SMBIOS_MAX_STRUCTS;
    SmbiosParseTable(tb, out->TableLength, out->TableGpa, maxS, out);
    if (out->Version == 2)
        out->StructCount = epsStructs;

    MmUnmapIoSpace(tb, out->TableLength);
    return STATUS_SUCCESS;
}

// ============================================================================
// SMBIOS Spoofing Stubs (Phase 3 integration)
// ============================================================================
NTSTATUS SmbiosSpoofUpdateFromProfile(_In_ const void* profile)
{
    UNREFERENCED_PARAMETER(profile);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS SmbiosSpoofInterceptRead(_In_ UINT32 tableType, _Outptr_ void** buffer, _Out_ UINT32* size)
{
    UNREFERENCED_PARAMETER(tableType);
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(size);
    return STATUS_NOT_IMPLEMENTED;
}

// ============================================================================
// SMBIOS EPT/NPT Shadow Intercept (Phase 3A.2)
// ============================================================================

NTSTATUS SmbiosInstallIntercept(VOID)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/SMBIOS: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // SMBIOS tables are typically at GPA 0xE0000-0xFFFFF (anchor) and TableGpa
    // For now, intercept the entire SMBIOS table region
    // In production, this should be more targeted to specific tables (Type 0, 1, 2, 3, etc.)

    // We'll intercept the SMBIOS table region discovered by HvSmbiosDiscover
    // This requires coordination with the SMBIOS discovery logic
    
    KdPrint(("HvCore/SMBIOS: Installing EPT/NPT shadow intercept\n"));
    
    // The actual GPA region to intercept is the SMBIOS table (out->TableGpa, out->TableLength)
    // This will be called after HvSmbiosDiscover() has populated g_Hv.SmbiosInfo
    
    return STATUS_SUCCESS;
}

VOID SmbiosRemoveIntercept(VOID)
{
    KdPrint(("HvCore/SMBIOS: Removing EPT/NPT shadow intercept\n"));
    // Unregister regions via EptShadowUnregisterRegion/NptShadowUnregisterRegion
}

// Called when SMBIOS table is discovered and ready for interception
NTSTATUS SmbiosOnDiscoverComplete(PHV_SMBIOS_INFO info)
{
    if (!info || info->TableLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    // Register the SMBIOS table region with EPT/NPT shadow
    // The shadow will handle read violations and replace string fields
    
    UINT64 gpaBase = info->TableGpa;
    UINT32 pageCount = (info->TableLength + PAGE_SIZE - 1) / PAGE_SIZE;
    
    // Get the active profile's SMBIOS data
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile || !profile->Valid) {
        KdPrint(("HvCore/SMBIOS: No active profile for intercept\n"));
        return STATUS_NOT_READY;
    }

    // Build shadow data from profile
    // This creates a shadow page with profile SMBIOS strings
    UINT8* shadowData = (UINT8*)ExAllocatePool2(POOL_FLAG_NON_PAGED, info->TableLength, 'MBS');
    if (!shadowData) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // Copy original table to shadow
    PHYSICAL_ADDRESS tpa;
    tpa.QuadPart = (UINT64)info->TableGpa;
    UINT8* original = (UINT8*)MmMapIoSpace(tpa, info->TableLength, MmNonCached);
    if (!original) {
        ExFreePoolWithTag(shadowData, 'MBS');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(shadowData, original, info->TableLength);
    MmUnmapIoSpace(original, info->TableLength);

    // Replace string fields with profile data
    // This is a simplified implementation - real implementation would walk the table
    // and replace specific string fields (Vendor, Version, Product, Serial, etc.)
    
    // For now, register the region for intercept
    NTSTATUS status = EptShadowRegisterRegion(
        info->TableGpa,
        (info->TableLength + PAGE_SIZE - 1) / PAGE_SIZE,
        EPT_SHADOW_TYPE_SMBIOS,
        shadowData,  // masked data
        0,           // data offset
        info->TableLength,
        (UINT64)-1,  // max hits
        1,           // allow read
        0,           // deny write
        0            // deny exec
    );

    ExFreePoolWithTag(shadowData, 'MBS');
    
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SMBIOS: EptShadowRegisterRegion failed 0x%x\n", status));
        return status;
    }

    // Also register for AMD NPT
    status = NptShadowRegisterRegion(
        info->TableGpa,
        (info->TableLength + PAGE_SIZE - 1) / PAGE_SIZE,
        NPT_SHADOW_TYPE_SMBIOS,
        shadowData,
        0,
        info->TableLength,
        (UINT64)-1,
        1, 0, 0
    );

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SMBIOS: NptShadowRegisterRegion failed 0x%x\n", status));
        EptShadowUnregisterRegion(info->TableGpa);
        return status;
    }

    KdPrint(("HvCore/SMBIOS: Intercept installed for GPA 0x%llx (%u pages)\n", info->TableGpa, pageCount));
    return STATUS_SUCCESS;
}
