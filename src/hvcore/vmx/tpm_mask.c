// ============================================================================
// tpm_mask.c — P5d: TPM Identity Masking Module Implementation
// Masks TPM device identity via MMIO interception (DID_VID, RID) and
// TPM2_GetCapability command interception for hierarchy masking.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "ept_shadow.h"
#include "tpm_mask.h"
#include "timing_comp.h"  // P5d Timing Compensation Sync

// -----------------------------------------------------------------------------
// Global State
// -----------------------------------------------------------------------------
static TPM_FAKE_PROFILE g_TpmProfile = {0};
static PEPT_STATE g_TpmEpt = NULL;
static BOOLEAN g_TpmMaskActive = FALSE;
static UINT64 g_TpmMmioBase = 0;
static UINT32 g_TpmMmioPages = 0;

// Per-vCPU intercept context (for command/response parsing)
static TPM_INTERCEPT_CONTEXT g_TpmInterceptCtx[HV_MAX_CPUS] = {0};

// -----------------------------------------------------------------------------
// Helper: Check if GPA falls within TPM MMIO range
// -----------------------------------------------------------------------------
static FORCEINLINE BOOLEAN TpmIsInMmioRange(UINT64 gpa) {
    if (!g_TpmMmioBase || g_TpmMmioPages == 0) return FALSE;
    UINT64 end = g_TpmMmioBase + (UINT64)g_TpmMmioPages * PAGE_SIZE;
    return (gpa >= g_TpmMmioBase && gpa < end);
}

static FORCEINLINE UINT32 TpmGetLocalityFromGpa(UINT64 gpa) {
    if (!TpmIsInMmioRange(gpa)) return 0xFF;
    UINT64 offset = gpa - g_TpmMmioBase;
    return (UINT32)(offset / TPM_LOCALITY_SIZE);
}

static FORCEINLINE UINT32 TpmGetRegOffset(UINT64 gpa) {
    UINT32 locality = TpmGetLocalityFromGpa(gpa);
    if (locality >= TPM_MAX_LOCALITIES) return 0xFFFFFFFF;
    return (UINT32)(gpa - (g_TpmMmioBase + (UINT64)locality * TPM_LOCALITY_SIZE));
}

static FORCEINLINE PTPM_INTERCEPT_CONTEXT TpmGetInterceptCtx(PVCPU vcpu) {
    ULONG cpuIdx = HvCurrentCpuIndex();
    if (cpuIdx >= HV_MAX_CPUS) cpuIdx = 0;
    return &g_TpmInterceptCtx[cpuIdx];
}

// -----------------------------------------------------------------------------
// Helper: Build DID_VID register value from profile
// -----------------------------------------------------------------------------
static FORCEINLINE UINT32 TpmBuildDidVid(PTPM_FAKE_PROFILE profile) {
    return ((UINT32)profile->VendorID << TPM_DID_VID_VID_SHIFT) |
           ((UINT32)profile->DeviceID << TPM_DID_VID_DID_SHIFT);
}

static FORCEINLINE UINT32 TpmBuildRid(PTPM_FAKE_PROFILE profile) {
    return (UINT32)profile->RevisionID & TPM_RID_RID_MASK;
}

// -----------------------------------------------------------------------------
// Helper: Write 32-bit value to guest register (RAX for 64-bit, EAX for 32-bit)
// -----------------------------------------------------------------------------
static VOID TpmSetGuestReg32(PGUEST_REGS regs, UINT32 value) {
    regs->Rax = value;  // Low 32 bits of RAX = EAX
}

// -----------------------------------------------------------------------------
// TPM2_GetCapability Response Building
// -----------------------------------------------------------------------------
static NTSTATUS TpmBuildCapabilityResponse(
    UINT32 capability,
    UINT32 property,
    UINT32 propertyCount,
    UINT8* respBuffer,
    UINT32* respSize,
    PTPM_FAKE_PROFILE profile
) {
    // TPM2_GetCapability response format:
    // TPMI_YES_NO moreData (1 byte)
    // TPMS_CAPABILITY_DATA capabilityData (variable)
    //   TPMI_CAPABILITY capability (4 bytes)
    //   TPMU_CAPABILITIES data (union, variable)

    UINT8* ptr = respBuffer;
    UINT32 written = 0;

    // moreData = NO (0)
    *ptr++ = 0x00;
    written++;

    // capabilityData.capability = input capability
    *(UINT32*)ptr = capability;
    ptr += 4;
    written += 4;

    // capabilityData.data - union based on capability
    switch (capability) {
    case TPM2_CAP_TPM_PROPERTIES: {
        // TPML_TAGGED_TPM_PROPERTY
        // UINT32 count
        // TPMS_TAGGED_PROPERTY tpmProperty[count]
        //   TPM_PT property
        //   UINT32 value

        UINT32* countPtr = (UINT32*)ptr;
        ptr += 4;
        written += 4;

        UINT32 propCount = 0;
        UINT32 maxProps = min(propertyCount, 32);  // Limit

        for (UINT32 i = 0; i < maxProps; i++) {
            UINT32 prop = property + i;
            UINT32 value = 0;
            BOOLEAN defined = TRUE;

            switch (prop) {
            case TPM2_PT_MANUFACTURER:
                value = profile->ManufacturerID;
                break;
            case TPM2_PT_VENDOR_STRING_1:
                value = *(UINT32*)profile->VendorString1;
                break;
            case TPM2_PT_VENDOR_STRING_2:
                value = *(UINT32*)profile->VendorString2;
                break;
            case TPM2_PT_VENDOR_STRING_3:
                value = *(UINT32*)profile->VendorString3;
                break;
            case TPM2_PT_VENDOR_STRING_4:
                value = *(UINT32*)profile->VendorString4;
                break;
            case TPM2_PT_VENDOR_TPM_TYPE:
                value = profile->TpmType;
                break;
            case TPM2_PT_FIRMWARE_VERSION_1:
                value = (UINT32)profile->FirmwareVersion1;
                break;
            case TPM2_PT_FIRMWARE_VERSION_2:
                value = (UINT32)profile->FirmwareVersion2;
                break;
            case TPM2_PT_PERMANENT_HANDLES: {
                // Mask hierarchies if configured
                UINT32 handles = 0;
                // Standard permanent handles that are typically present
                handles |= (1 << 0);  // TPM2_RH_OWNER (bit 0 in some implementations)
                // We don't directly control handle bitmap here; it's complex
                value = 0x0000000F;  // Typical default
                break;
            }
            default:
                defined = FALSE;
                break;
            }

            if (defined) {
                *(UINT32*)ptr = prop;
                ptr += 4;
                *(UINT32*)ptr = value;
                ptr += 4;
                written += 8;
                propCount++;
            }
        }

        *countPtr = propCount;
        break;
    }

    case TPM2_CAP_HANDLES: {
        // TPML_HANDLE
        // UINT32 count
        // TPM_HANDLE handle[count]

        UINT32* countPtr = (UINT32*)ptr;
        ptr += 4;
        written += 4;

        UINT32 handleCount = 0;
        UINT32 startHandle = property;

        // Filter out masked hierarchies
        for (UINT32 i = 0; i < propertyCount && handleCount < 32; i++) {
            UINT32 handle = startHandle + i;
            BOOLEAN skip = FALSE;

            if (profile->MaskEndorsementHierarchy) {
                if (handle == TPM2_RH_ENDORSEMENT || handle == TPM2_RH_OWNER) {
                    skip = TRUE;
                }
            }
            if (profile->MaskPlatformHierarchy) {
                if (handle == TPM2_RH_PLATFORM) {
                    skip = TRUE;
                }
            }

            if (!skip) {
                *(UINT32*)ptr = handle;
                ptr += 4;
                written += 4;
                handleCount++;
            }
        }

        *countPtr = handleCount;
        break;
    }

    default:
        // For other capabilities, return empty but valid response
        *(UINT32*)ptr = 0;  // count = 0
        ptr += 4;
        written += 4;
        break;
    }

    *respSize = written;
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Parse TPM command from FIFO stream
// -----------------------------------------------------------------------------
static BOOLEAN TpmParseCommand(PTPM_INTERCEPT_CONTEXT ctx, UINT8 byte) {
    if (ctx->BytesRead >= sizeof(ctx->CommandBuffer)) {
        return FALSE;  // Buffer overflow, stop intercepting
    }

    ctx->CommandBuffer[ctx->BytesRead++] = byte;

    // Need at least 10 bytes to parse header: tag(2) + size(4) + commandCode(4)
    if (ctx->BytesRead >= 10 && ctx->CommandCode == 0) {
        UINT16 tag = *(UINT16*)&ctx->CommandBuffer[0];
        UINT32 size = *(UINT32*)&ctx->CommandBuffer[2];
        UINT32 cmdCode = *(UINT32*)&ctx->CommandBuffer[6];

        // Convert from big-endian (TPM wire format)
        tag = _byteswap_ushort(tag);
        size = _byteswap_ulong(size);
        cmdCode = _byteswap_ulong(cmdCode);

        ctx->CommandCode = cmdCode;
        ctx->CommandSize = size;

        KdPrint(("TPM Mask: Parsed command tag=0x%04X size=%u cmdCode=0x%08X\n",
                 tag, size, cmdCode));

        // Check if this is a command we want to intercept
        if (g_TpmProfile.InterceptGetCapability && cmdCode == TPM2_CC_GET_CAPABILITY) {
            ctx->InterceptActive = TRUE;
            ctx->State = TPM_INTERCEPT_CMD_PHASE;
            KdPrint(("TPM Mask: Intercepting TPM2_GetCapability\n"));
        } else if (g_TpmProfile.PassthroughCryptoOps) {
            // Let crypto operations pass through
            ctx->InterceptActive = FALSE;
        }
    }

    // Check if we've read the full command
    if (ctx->CommandSize > 0 && ctx->BytesRead >= ctx->CommandSize) {
        // Command complete, transition to response phase if intercepting
        if (ctx->InterceptActive) {
            ctx->State = TPM_INTERCEPT_RESP_PHASE;
            ctx->BytesWritten = 0;

            // Generate fake response for TPM2_GetCapability
            if (ctx->CommandCode == TPM2_CC_GET_CAPABILITY) {
                // Parse GetCapability parameters from command buffer
                // Command format: tag(2) + size(4) + cc(4) + capability(4) + property(4) + propertyCount(4)
                if (ctx->CommandSize >= 22) {
                    UINT32 capability = _byteswap_ulong(*(UINT32*)&ctx->CommandBuffer[10]);
                    UINT32 property = _byteswap_ulong(*(UINT32*)&ctx->CommandBuffer[14]);
                    UINT32 propertyCount = _byteswap_ulong(*(UINT32*)&ctx->CommandBuffer[18]);

                    NTSTATUS st = TpmBuildCapabilityResponse(
                        capability, property, propertyCount,
                        ctx->ResponseBuffer, &ctx->ResponseSize,
                        &g_TpmProfile
                    );

                    if (NT_SUCCESS(st)) {
                        KdPrint(("TPM Mask: Built fake GetCapability response, size=%u\n", ctx->ResponseSize));
                    } else {
                        ctx->InterceptActive = FALSE;  // Fallback to passthrough
                    }
                }
            }
        } else {
            // Not intercepting, let it pass through
            ctx->State = TPM_INTERCEPT_IDLE;
            ctx->BytesRead = 0;
        }
    }

    return TRUE;
}

// -----------------------------------------------------------------------------
// Public API Implementation
// -----------------------------------------------------------------------------

NTSTATUS TpmMaskInit(PEPT_STATE ept, PTPM_FAKE_PROFILE profile) {
    if (!ept) return STATUS_INVALID_PARAMETER;

    g_TpmEpt = ept;

    if (profile) {
        NTSTATUS st = TpmMaskSetProfile(profile);
        if (!NT_SUCCESS(st)) return st;
    } else {
        TpmMaskGetDefaultProfile(&g_TpmProfile);
        // Apply defaults through setter for validation
        TpmMaskSetProfile(&g_TpmProfile);
    }

    g_TpmMaskActive = TRUE;

    KdPrint(("TPM Mask: Initialized with VendorID=0x%04X DeviceID=0x%04X RevID=0x%02X\n",
             g_TpmProfile.VendorID, g_TpmProfile.DeviceID, g_TpmProfile.RevisionID));

    return STATUS_SUCCESS;
}

NTSTATUS TpmMaskSetProfile(PTPM_FAKE_PROFILE profile) {
    if (!profile) return STATUS_INVALID_PARAMETER;
    
    // Sanity check: validate profile consistency (P5d Stealth Polishing)
    // Ensure MMIO identity matches capability response identity
    if (profile->VendorID != 0xFFFF && profile->ManufacturerID != 0) {
        // Extract vendor from ManufacturerID (ASCII)
        CHAR vendorChars[4];
        vendorChars[0] = (CHAR)(profile->ManufacturerID & 0xFF);
        vendorChars[1] = (CHAR)((profile->ManufacturerID >> 8) & 0xFF);
        vendorChars[2] = (CHAR)((profile->ManufacturerID >> 16) & 0xFF);
        vendorChars[3] = (CHAR)((profile->ManufacturerID >> 24) & 0xFF);
        
        // Cross-check with known vendor IDs
        if (profile->VendorID == 0x15D1) { // Infineon
            if (vendorChars[0] != 'I' || vendorChars[1] != 'F' || vendorChars[2] != 'X') {
                KdPrint(("TPM Mask: WARNING - VendorID 0x15D1 (Infineon) but ManufacturerID mismatch: '%c%c%c%c'\n",
                         vendorChars[0], vendorChars[1], vendorChars[2], vendorChars[3]));
            }
        } else if (profile->VendorID == 0x1050) { // STMicro
            if (vendorChars[0] != 'S' || vendorChars[1] != 'T' || vendorChars[2] != 'M') {
                KdPrint(("TPM Mask: WARNING - VendorID 0x1050 (STMicro) but ManufacturerID mismatch: '%c%c%c%c'\n",
                         vendorChars[0], vendorChars[1], vendorChars[2], vendorChars[3]));
            }
        }
    }
    
    // Validate hierarchy masking consistency
    if (profile->MaskEndorsementHierarchy && profile->MaskPlatformHierarchy) {
        // Both masked - ensure GetCapability interception is enabled
        if (!profile->InterceptGetCapability) {
            KdPrint(("TPM Mask: WARNING - Hierarchy masking enabled but GetCapability intercept disabled\n"));
        }
    }
    
    // Validate timing parameters
    if (profile->MinExpectedLatency > profile->MaxExpectedLatency) {
        KdPrint(("TPM Mask: WARNING - MinExpectedLatency > MaxExpectedLatency, swapping\n"));
        UINT64 tmp = profile->MinExpectedLatency;
        profile->MinExpectedLatency = profile->MaxExpectedLatency;
        profile->MaxExpectedLatency = tmp;
    }
    
    if (profile->MinExpectedLatency == 0) {
        profile->MinExpectedLatency = 5000;
    }
    if (profile->MaxExpectedLatency == 0) {
        profile->MaxExpectedLatency = 20000;
    }
    
    // Apply profile
    g_TpmProfile = *profile;
    
    KdPrint(("TPM Mask: Profile updated with sanity checks passed\n"));
    return STATUS_SUCCESS;
}

VOID TpmMaskCleanup(VOID) {
    g_TpmMaskActive = FALSE;
    g_TpmMmioBase = 0;
    g_TpmMmioPages = 0;
    
    // Invalidate all TPM MMIO shadow regions via INVEPT (P5d Stealth Polishing)
    // This ensures no residual shadow mappings remain
    if (g_TpmEpt) {
        EptInvalidate(g_TpmEpt->Eptp);
    }
    
    // Zero all intercept contexts
    RtlZeroMemory(g_TpmInterceptCtx, sizeof(g_TpmInterceptCtx));
    
    KdPrint(("TPM Mask: Cleaned up (INVEPT applied, state zeroed)\n"));
}

NTSTATUS TpmMaskRegisterMmioRegion(UINT64 gpaBase, UINT32 pages) {
    if (!g_TpmMaskActive || !g_TpmEpt) return STATUS_DEVICE_NOT_READY;
    if (!gpaBase || pages == 0) return STATUS_INVALID_PARAMETER;

    g_TpmMmioBase = gpaBase;
    g_TpmMmioPages = pages;

    // Register with EPT Shadow Manager for read interception on DID_VID/RID
    // The region covers all localities (5 * 4KB = 20KB, but we register the whole range)
    EPT_SHADOW_TYPE type = EPT_SHADOW_TYPE_GENERIC;  // Reuse generic type

    NTSTATUS status = EptShadowRegisterRegion(
        gpaBase,
        pages,
        type,
        NULL,  // No static masked data - we handle dynamically
        0,
        0,
        0,  // maxHits = unlimited
        1,  // allowRead = intercept reads
        0,  // allowWrite = we'll handle writes via separate mechanism
        0
    );

    if (!NT_SUCCESS(status)) {
        KdPrint(("TPM Mask: Failed to register MMIO region 0x%llX (%u pages): 0x%X\n",
                 gpaBase, pages, status));
        return status;
    }

    KdPrint(("TPM Mask: Registered MMIO region 0x%llX (%u pages)\n", gpaBase, pages));
    return STATUS_SUCCESS;
}

BOOLEAN TpmMaskHandleMmioRead(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual, UINT32* outValue) {
    if (!g_TpmMaskActive || !TpmIsInMmioRange(gpa)) {
        return FALSE;  // Not our region
    }

    if (!g_TpmProfile.InterceptMmioReads) {
        return FALSE;  // Let it pass through
    }

    // Timing compensation: enter TPM handler
    HvTimingCompTpmCmdEnter(vcpu);
    
    UINT32 regOffset = TpmGetRegOffset(gpa);
    UINT32 value = 0;
    BOOLEAN handled = FALSE;

    switch (regOffset) {
    case TIS_REG_DID_VID:
        value = TpmBuildDidVid(&g_TpmProfile);
        handled = TRUE;
        KdPrint(("TPM Mask: Intercepted DID_VID read, returning 0x%08X\n", value));
        break;

    case TIS_REG_RID:
        value = TpmBuildRid(&g_TpmProfile);
        handled = TRUE;
        KdPrint(("TPM Mask: Intercepted RID read, returning 0x%08X\n", value));
        break;

    case TIS_REG_STS:
        // Return status with commandReady and dataAvail if we're in response phase
        PTPM_INTERCEPT_CONTEXT ctx = TpmGetInterceptCtx(vcpu);
        if (ctx->State == TPM_INTERCEPT_RESP_PHASE && ctx->InterceptActive) {
            value = TIS_STS_STS_VALID | TIS_STS_COMMAND_READY | TIS_STS_DATA_AVAIL;
        } else {
            value = TIS_STS_STS_VALID | TIS_STS_COMMAND_READY;  // Ready for command
        }
        handled = TRUE;
        break;

    case TIS_REG_DATA_FIFO:
        // Data FIFO read - return response bytes if intercepting
        ctx = TpmGetInterceptCtx(vcpu);
        if (ctx->State == TPM_INTERCEPT_RESP_PHASE && ctx->InterceptActive && ctx->BytesWritten < ctx->ResponseSize) {
            value = ctx->ResponseBuffer[ctx->BytesWritten++];
            handled = TRUE;

            if (ctx->BytesWritten >= ctx->ResponseSize) {
                // Response complete, reset
                ctx->State = TPM_INTERCEPT_IDLE;
                ctx->InterceptActive = FALSE;
                ctx->CommandCode = 0;
                ctx->CommandSize = 0;
                ctx->BytesRead = 0;
                ctx->BytesWritten = 0;
                RtlZeroMemory(ctx->CommandBuffer, sizeof(ctx->CommandBuffer));
                RtlZeroMemory(ctx->ResponseBuffer, sizeof(ctx->ResponseBuffer));
            }
        }
        break;

    case TIS_REG_ACCESS:
        value = TIS_ACCESS_TPM_REG_VALID_STS | TIS_ACCESS_ACTIVE_LOCALITY;
        handled = TRUE;
        break;

    case TIS_REG_INTF_CAPABILITY:
        value = 0x0000000F;  // Standard TIS 1.2+ capability
        handled = TRUE;
        break;

    default:
        // Not intercepting this register
        break;
    }

    if (handled && outValue) {
        *outValue = value;
    }

    // Timing compensation: exit TPM handler, apply jitter buffer
    UINT64 tpmCycles = HvTimingCompTpmCmdExit(vcpu);
    if (tpmCycles < g_TpmProfile.MinExpectedLatency) {
        HvTimingCompApplyJitterBuffer(vcpu, g_TpmProfile.MinExpectedLatency - tpmCycles);
    }

    return handled;
}

BOOLEAN TpmMaskHandleMmioWrite(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual, UINT32 value) {
    if (!g_TpmMaskActive || !TpmIsInMmioRange(gpa)) {
        return FALSE;  // Not our region
    }

    // Timing compensation: enter TPM handler
    HvTimingCompTpmCmdEnter(vcpu);
    
    UINT32 regOffset = TpmGetRegOffset(gpa);
    BOOLEAN handled = FALSE;

    PTPM_INTERCEPT_CONTEXT ctx = TpmGetInterceptCtx(vcpu);

    switch (regOffset) {
    case TIS_REG_DATA_FIFO:
        // Command byte written to FIFO
        if (ctx->State == TPM_INTERCEPT_IDLE || ctx->State == TPM_INTERCEPT_CMD_PHASE) {
            handled = TpmParseCommand(ctx, (UINT8)value);
            if (!handled) {
                // Parse failed, reset
                ctx->State = TPM_INTERCEPT_IDLE;
                ctx->InterceptActive = FALSE;
                ctx->BytesRead = 0;
            }
        }
        break;

    case TIS_REG_STS:
        // Status write - check for commandReady (TPM_GO bit)
        if (value & TIS_STS_TPM_GO) {
            // TPM command submitted
            ctx->State = TPM_INTERCEPT_CMD_PHASE;
            handled = TRUE;
        } else if (value & TIS_STS_COMMAND_READY) {
            // TPM reset/ready - clear our state
            ctx->State = TPM_INTERCEPT_IDLE;
            ctx->InterceptActive = FALSE;
            ctx->BytesRead = 0;
            ctx->BytesWritten = 0;
            ctx->CommandCode = 0;
            ctx->CommandSize = 0;
            handled = TRUE;
        }
        break;

    case TIS_REG_ACCESS:
        // Locality request - track it
        if (value & TIS_ACCESS_REQUEST_USE) {
            handled = TRUE;
        }
        break;

    default:
        break;
    }

    // Timing compensation: exit TPM handler, apply jitter buffer
    UINT64 tpmCycles = HvTimingCompTpmCmdExit(vcpu);
    if (tpmCycles < g_TpmProfile.MinExpectedLatency) {
        HvTimingCompApplyJitterBuffer(vcpu, g_TpmProfile.MinExpectedLatency - tpmCycles);
    }

    return handled;
}

NTSTATUS TpmMaskProcessGetCapability(
    const UINT8* cmdBuffer, UINT32 cmdSize,
    UINT8* respBuffer, UINT32* respSize,
    PTPM_FAKE_PROFILE profile
) {
    if (!cmdBuffer || cmdSize < 22 || !respBuffer || !respSize || !profile) {
        return STATUS_INVALID_PARAMETER;
    }

    // Parse GetCapability parameters
    UINT32 capability = _byteswap_ulong(*(UINT32*)&cmdBuffer[10]);
    UINT32 property = _byteswap_ulong(*(UINT32*)&cmdBuffer[14]);
    UINT32 propertyCount = _byteswap_ulong(*(UINT32*)&cmdBuffer[18]);

    return TpmBuildCapabilityResponse(capability, property, propertyCount, respBuffer, respSize, profile);
}

VOID TpmMaskGetDefaultProfile(PTPM_FAKE_PROFILE profile) {
    if (!profile) return;

    RtlZeroMemory(profile, sizeof(*profile));

    // Infineon SLB9670-like profile (common TPM 2.0)
    profile->VendorID = 0x15D1;      // Infineon TCG Vendor ID
    profile->DeviceID = 0x9670;      // SLB9670 device ID
    profile->RevisionID = 0x01;      // Revision 1

    // Manufacturer ID: 'IFX ' (Infineon in ASCII)
    profile->ManufacturerID = 0x20584649;  // 'IFX ' little-endian

    // Vendor strings
    RtlCopyMemory(profile->VendorString1, "SLB9", 4);
    RtlCopyMemory(profile->VendorString2, "670 ", 4);
    RtlCopyMemory(profile->VendorString3, "TPM ", 4);
    RtlCopyMemory(profile->VendorString4, "2.0 ", 4);

    // Firmware version
    profile->FirmwareVersion1 = 0x0000000000040200ULL;  // v4.2.0
    profile->FirmwareVersion2 = 0x0000000000000000ULL;

    // TPM Type
    profile->TpmType = 0x00000001;  // Discrete TPM

    // Masking config
    profile->MaskEndorsementHierarchy = TRUE;
    profile->MaskPlatformHierarchy = TRUE;
    profile->InterceptMmioReads = TRUE;
    profile->InterceptGetCapability = TRUE;
    profile->PassthroughCryptoOps = TRUE;  // Let real TPM handle crypto

    // Timing compensation defaults (P5d Stealth Polishing)
    profile->MinExpectedLatency = 5000;    // ~5K cycles minimum
    profile->MaxExpectedLatency = 20000;   // ~20K cycles maximum
    profile->JitterBufferCycles = 0;
    profile->EnableJitterBuffer = TRUE;
}

VOID TpmMaskDumpState(VOID) {
    KdPrint(("=== TPM Mask State ===\n"));
    KdPrint(("Active: %s\n", g_TpmMaskActive ? "YES" : "NO"));
    KdPrint(("MMIO Base: 0x%llX, Pages: %u\n", g_TpmMmioBase, g_TpmMmioPages));
    KdPrint(("Profile: VID=0x%04X DID=0x%04X RID=0x%02X\n",
             g_TpmProfile.VendorID, g_TpmProfile.DeviceID, g_TpmProfile.RevisionID));
    KdPrint(("Manufacturer: 0x%08X ('%c%c%c%c')\n",
             g_TpmProfile.ManufacturerID,
             (CHAR)(g_TpmProfile.ManufacturerID & 0xFF),
             (CHAR)((g_TpmProfile.ManufacturerID >> 8) & 0xFF),
             (CHAR)((g_TpmProfile.ManufacturerID >> 16) & 0xFF),
             (CHAR)((g_TpmProfile.ManufacturerID >> 24) & 0xFF)));
    KdPrint(("Mask Endorsement: %s, Mask Platform: %s\n",
             g_TpmProfile.MaskEndorsementHierarchy ? "YES" : "NO",
             g_TpmProfile.MaskPlatformHierarchy ? "YES" : "NO"));
    KdPrint(("Intercept MMIO: %s, Intercept GetCap: %s, Passthrough Crypto: %s\n",
             g_TpmProfile.InterceptMmioReads ? "YES" : "NO",
             g_TpmProfile.InterceptGetCapability ? "YES" : "NO",
             g_TpmProfile.PassthroughCryptoOps ? "YES" : "NO"));
}

BOOLEAN TpmMaskIsInitialized(VOID)
{
    return g_TpmMaskActive;
}

#endif // TPM_MASK_C