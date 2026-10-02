// ============================================================================
// dma_channel.h — DMA Covert Channel + PCIe Masking
// PCIe enum+BAR mapping, DMA buffers, ChaCha20-Poly1305, PCIe config masking
// ============================================================================
#pragma once

#include "hvcore.h"
#include "hardware/hw_types.h"

// ============================================================================
// DMA Channel Constants
// ============================================================================
#define DMA_CHANNEL_MAGIC       0x444D4143  // 'DMAC'
#define DMA_CHANNEL_VERSION     1

#define DMA_BUFFER_COHERENT     0
#define DMA_BUFFER_UNCACHED     1
#define DMA_BUFFER_WRITE_COMBINE 2

#define DMA_CHANNEL_MAX         16
#define DMA_BUFFER_MAX_SIZE     (64 * 1024)

// ============================================================================
// DMA Buffer
// ============================================================================
typedef struct _DMA_BUFFER {
    UINT64 Pa;
    PVOID Va;
    UINT32 Size;
    UINT32 Type;  // DMA_BUFFER_COHERENT/UNCACHED/WRITE_COMBINE
    UINT32 Tag;
    BOOLEAN Mapped;
    KSPIN_LOCK Lock;
} DMA_BUFFER, *PDMA_BUFFER;

// ============================================================================
// DMA Ring Buffer (async TX/RX)
// ============================================================================
#define DMA_RING_SIZE         4096

typedef struct _DMA_RING {
    UINT64 Pa;
    PVOID Va;
    UINT32 Size;
    UINT32 Head;
    UINT32 Tail;
    UINT32 Count;
    KSPIN_LOCK Lock;
} DMA_RING, *PDMA_RING;

// ============================================================================
// PCIe Device Masking
// ============================================================================
#define PCIE_MASK_MAX_DEVICES    64

typedef struct _PCIE_MASK_CONFIG {
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT16 SubVendorId;
    UINT16 SubDeviceId;
    UINT8  RevisionId;
    UINT8  ClassCode[3];
    BOOLEAN HideDevice;
    UINT16 FakeVendorId;
    UINT16 FakeDeviceId;
    UINT16 FakeSubVendorId;
    UINT16 FakeSubDeviceId;
    UINT8  FakeRevisionId;
    UINT8  FakeClassCode[3];
    BOOLEAN HideBars[6];
    UINT64 FakeBarValues[6];
    BOOLEAN MaskCapabilities[32];
    UINT32 CapMaskCount;
} PCIE_MASK_CONFIG, *PPCIE_MASK_CONFIG;

typedef struct _PCIE_DEVICE_STATE {
    UINT64 GpaBase;
    UINT64 BarPa[6];
    PVOID BarVa[6];
    UINT32 BarSize[6];
    BOOLEAN Masked;
    PCIE_MASK_CONFIG MaskConfig;
} PCIE_DEVICE_STATE, *PPCIE_DEVICE_STATE;

// ============================================================================
// DMA Channel State
// ============================================================================
typedef struct _DMA_CHANNEL_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    
    // Buffers
    DMA_BUFFER Buffers[16];
    UINT32 BufferCount;
    
    // Rings
    struct {
        DMA_RING Tx;
        DMA_RING Rx;
    } Rings[16];
    UINT32 RingCount;
    
    // PCIe Masking
    struct {
        BOOLEAN Enabled;
        // Device states would be tracked here
    } PcieMasking;
    
    // Crypto
    UINT8 SessionKey[32];
    UINT8 ClientNonce[16];
    UINT8 ServerNonce[16];
    BOOLEAN KeysDerived;
    UINT32 NextMessageId;
    UINT32 SequenceNumber;
    
    // Stats
    UINT64 BytesSent;
    UINT64 BytesReceived;
    UINT64 Encrypted;
    UINT64 Decrypted;
} DMA_CHANNEL_STATE, *PDMA_CHANNEL_STATE;

// ============================================================================
// DMA Channel API
// ============================================================================
NTSTATUS DmaChannelGlobalInit(VOID);
VOID DmaChannelGlobalCleanup(VOID);
NTSTATUS DmaChannelVcpuInit(PVCPU vcpu);
VOID DmaChannelVcpuCleanup(PVCPU vcpu);

NTSTATUS DmaChannelCreateBuffer(PVCPU vcpu, UINT32 size, UINT32 type, PDMA_BUFFER* outBuffer);
NTSTATUS DmaChannelDestroyBuffer(PDMA_BUFFER buffer);

NTSTATUS DmaChannelStartRing(UINT32 ringIndex, UINT32 size);
VOID DmaChannelStopRing(UINT32 ringIndex);
NTSTATUS DmaChannelRingWrite(UINT32 ringIndex, const VOID* data, UINT32 size);
NTSTATUS DmaChannelRingRead(UINT32 ringIndex, PVOID buffer, UINT32 size, PUINT32 outSize);

NTSTATUS DmaChannelPcieMaskDevice(const PCIE_MASK_CONFIG* config);
VOID DmaChannelPcieUnmaskDevice(UINT16 vendorId, UINT16 deviceId);
NTSTATUS DmaChannelPcieSpoofBar(UINT16 vendorId, UINT16 deviceId, UINT8 barIndex, UINT64 fakePa);
NTSTATUS DmaChannelPcieMaskCapabilities(UINT16 vendorId, UINT16 deviceId, UINT32* capMask, UINT32 count);
NTSTATUS DmaChannelPcieHideDevice(UINT16 vendorId, UINT16 deviceId);

NTSTATUS DmaChannelStartTx(UINT32 ringIndex);
VOID DmaChannelStopTx(UINT32 ringIndex);
NTSTATUS DmaChannelTransfer(UINT32 ringIndex, const VOID* data, UINT32 size);

NTSTATUS DmaChannelInitCrypto(const UINT8* sessionKey, const UINT8* clientNonce, const UINT8* serverNonce);
NTSTATUS DmaChannelEncrypt(PVOID src, PVOID dst, UINT32 size);
NTSTATUS DmaChannelDecrypt(PVOID src, PVOID dst, UINT32 size);