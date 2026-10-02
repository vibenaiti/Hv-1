#pragma once

/*
 * Shared, allocation-free P4 policy helpers.
 * Deliberately independent of NDIS so the fail-closed predicate and MAC
 * snapshot encoding are unit-tested in user mode and reused by the driver.
 */

typedef unsigned char      NS_P4_U8;
typedef unsigned int       NS_P4_U32;
typedef unsigned long long NS_P4_U64;

#define NS_ETH_ADDR_LEN      6u
#define NS_MACCFG_ENABLED    ((NS_P4_U64)0x8000000000000000ULL)
#define NS_MACCFG_MASK       ((NS_P4_U64)0x0000FFFFFFFFFFFFULL)

#define NS_P4_F_NONE             0x00000000u
#define NS_P4_F_PATCHED          0x00000001u
#define NS_P4_F_DISABLED         0x00000002u
#define NS_P4_F_BAD_STATUS       0x00000004u
#define NS_P4_F_BAD_TYPE         0x00000008u
#define NS_P4_F_BAD_OID          0x00000010u
#define NS_P4_F_NULL_BUFFER      0x00000020u
#define NS_P4_F_BUFFER_MISMATCH  0x00000040u
#define NS_P4_F_BUFFER_LENGTH    0x00000080u
#define NS_P4_F_BYTES_WRITTEN    0x00000100u
#define NS_P4_F_BAD_STATE        0x00000200u
#define NS_P4_F_NULL_ORIGINAL    0x00000400u

typedef struct _NS_P4_PATCH_VIEW {
    NS_P4_U8 Enabled;
    NS_P4_U8 StatusSuccess;
    NS_P4_U8 CloneIsQuery;
    NS_P4_U8 OriginalIsQuery;
    NS_P4_U8 CloneIsPermanent;
    NS_P4_U8 OriginalIsPermanent;
    NS_P4_U8 Reserved[2];
    void* CloneBuffer;
    void* OriginalBuffer;
    NS_P4_U32 CloneBufferLength;
    NS_P4_U32 OriginalBufferLength;
    NS_P4_U32 BytesWritten;
} NS_P4_PATCH_VIEW;

#if defined(_MSC_VER)
#define NS_P4_INLINE static __forceinline
#else
#define NS_P4_INLINE static inline __attribute__((always_inline))
#endif

NS_P4_INLINE NS_P4_U32
NsP4EvaluatePatch(const NS_P4_PATCH_VIEW* view)
{
    /* Classify non-target requests before runtime gates so bypass counters stay
     * diagnostic instead of reporting every unrelated OID as "disabled". */
    if (!view->CloneIsQuery || !view->OriginalIsQuery)
        return NS_P4_F_BAD_TYPE;
    if (!view->CloneIsPermanent || !view->OriginalIsPermanent)
        return NS_P4_F_BAD_OID;
    if (!view->Enabled)
        return NS_P4_F_DISABLED;
    if (!view->StatusSuccess)
        return NS_P4_F_BAD_STATUS;
    if (view->CloneBuffer == 0 || view->OriginalBuffer == 0)
        return NS_P4_F_NULL_BUFFER;
    if (view->CloneBuffer != view->OriginalBuffer)
        return NS_P4_F_BUFFER_MISMATCH;
    if (view->CloneBufferLength < NS_ETH_ADDR_LEN ||
        view->OriginalBufferLength < NS_ETH_ADDR_LEN)
        return NS_P4_F_BUFFER_LENGTH;
    if (view->BytesWritten != NS_ETH_ADDR_LEN)
        return NS_P4_F_BYTES_WRITTEN;
    return NS_P4_F_PATCHED;
}

NS_P4_INLINE NS_P4_U64
NsP4PackMac(const NS_P4_U8 mac[NS_ETH_ADDR_LEN], NS_P4_U8 enabled)
{
    NS_P4_U64 value =
        ((NS_P4_U64)mac[0] << 0)  |
        ((NS_P4_U64)mac[1] << 8)  |
        ((NS_P4_U64)mac[2] << 16) |
        ((NS_P4_U64)mac[3] << 24) |
        ((NS_P4_U64)mac[4] << 32) |
        ((NS_P4_U64)mac[5] << 40);

    return (value & NS_MACCFG_MASK) |
           (enabled ? NS_MACCFG_ENABLED : 0);
}

NS_P4_INLINE void
NsP4UnpackMac(NS_P4_U64 config, NS_P4_U8 mac[NS_ETH_ADDR_LEN])
{
    NS_P4_U64 value = config & NS_MACCFG_MASK;
    mac[0] = (NS_P4_U8)(value >> 0);
    mac[1] = (NS_P4_U8)(value >> 8);
    mac[2] = (NS_P4_U8)(value >> 16);
    mac[3] = (NS_P4_U8)(value >> 24);
    mac[4] = (NS_P4_U8)(value >> 32);
    mac[5] = (NS_P4_U8)(value >> 40);
}

NS_P4_INLINE NS_P4_U64
NsP4ConfigWithEnabled(NS_P4_U64 current, NS_P4_U8 enabled)
{
    return (current & NS_MACCFG_MASK) |
           (enabled ? NS_MACCFG_ENABLED : 0);
}

NS_P4_INLINE NS_P4_U8
NsP4PrepareMacUpdate(
    NS_P4_U64 current,
    const NS_P4_U8 mac[NS_ETH_ADDR_LEN],
    NS_P4_U64* desired)
{
    if ((current & NS_MACCFG_ENABLED) != 0)
        return 0;

    *desired = NsP4PackMac(mac, 0);
    return 1;
}

#undef NS_P4_INLINE
