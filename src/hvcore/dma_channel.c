// ============================================================================
// dma_channel.c — Sprint 22: DMA-Based Covert Channel Implementation
// PCIe Config Space Masking, DMA buffer management, Ring buffers
// ============================================================================
#include "dma_channel.h"
#include "hv_synthesis.h"
#include "sev_snp.h"
#include "ept_shadow.h"

#include <ntddk.h>
#include <wdm.h>


// ============================================================================
// GLOBAL STATE
// ============================================================================
static PDMA_CHANNEL g_DmaChannels[8] = {0};
static UINT32 g_DmaChannelCount = 0;
static KSPIN_LOCK g_DmaGlobalLock;
static volatile LONG g_DmaInitialized = 0;
static UINT32 g_NextBufferId = 1;
static UINT32 g_NextChannelId = 1;
static UINT64 g_NextSequence = 1;

// Worker thread
static HANDLE g_DmaWorkerThread = NULL;
static KEVENT g_DmaWorkerEvent;
static BOOLEAN g_DmaWorkerActive = FALSE;

// ============================================================================
// FORWARD DECLARATIONS
// ============================================================================
static NTSTATUS DmaChannelGetAdapterInternal(PDMA_CHANNEL Channel);
static VOID DmaChannelPutAdapterInternal(PDMA_CHANNEL Channel);
static PDMA_BUFFER_DESC DmaChannelFindBufferInternal(PDMA_CHANNEL Channel, UINT32 BufferId);
static NTSTATUS DmaChannelBuildMdlForBufferInternal(PDMA_BUFFER_DESC Buffer);
static NTSTATUS DmaChannelMapBufferPagesInternal(PDMA_BUFFER_DESC Buffer);
static NTSTATUS DmaChannelAllocateRingsInternal(PDMA_CHANNEL Channel);
static VOID DmaChannelFreeRingsInternal(PDMA_CHANNEL Channel);
static NTSTATUS PcieReadConfigInternal(UINT8 Bus, UINT8 Device, UINT8 Function, UINT16 Offset, PVOID Buffer, UINT32 Length);
static NTSTATUS PcieWriteConfigInternal(UINT8 Bus, UINT8 Device, UINT8 Function, UINT16 Offset, PVOID Buffer, UINT32 Length);
static NTSTATUS PcieFindCapabilityInternal(UINT8 Bus, UINT8 Device, UINT8 Function, UINT8 CapId, PUINT8 CapOffset);
static NTSTATUS PcieFindExtendedCapabilityInternal(UINT8 Bus, UINT8 Device, UINT8 Function, UINT16 CapId, PUINT16 CapOffset);
static VOID DmaChannelWorkerThreadInternal(PVOID Context);
static VOID DmaChannelEncryptBufferInternal(PDMA_CHANNEL Channel, PVOID Data, UINT64 Size, UINT64 Tweak);
static VOID DmaChannelDecryptBufferInternal(PDMA_CHANNEL Channel, PVOID Data, UINT64 Size, UINT64 Tweak);

// ============================================================================
// INITIALIZATION
// ============================================================================
NTSTATUS DmaChannelInitialize(VOID)
{
    if (InterlockedCompareExchange(&g_DmaInitialized, 1, 0) != 0)
        return STATUS_ALREADY_INITIALIZED;

    KdPrint(("HvCore/DMA: Initializing DMA covert channel subsystem...\n"));

    KeInitializeSpinLock(&g_DmaGlobalLock);
    KeInitializeEvent(&g_DmaWorkerEvent, NotificationEvent, FALSE);

    // Start worker thread
    OBJECT_ATTRIBUTES objAttr;
    InitializeObjectAttributes(&objAttr, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    NTSTATUS status = PsCreateSystemThread(
        &g_DmaWorkerThread,
        THREAD_ALL_ACCESS,
        &objAttr,
        NULL,
        NULL,
        DmaChannelWorkerThreadInternal,
        NULL
    );

    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/DMA: Failed to create worker thread: 0x%08X\n", status));
        g_DmaInitialized = 0;
        return status;
    }

    g_DmaWorkerActive = TRUE;
    KdPrint(("HvCore/DMA: Initialized (worker thread started)\n"));
    return STATUS_SUCCESS;
}

VOID DmaChannelCleanup(VOID)
{
    if (!g_DmaInitialized)
        return;

    KdPrint(("HvCore/DMA: Cleaning up...\n"));

    // Signal worker thread to exit
    g_DmaWorkerActive = FALSE;
    KeSetEvent(&g_DmaWorkerEvent, IO_NO_INCREMENT, FALSE);

    // Wait for thread
    if (g_DmaWorkerThread) {
        KeWaitForSingleObject(g_DmaWorkerThread, Executive, KernelMode, FALSE, NULL);
        ZwClose(g_DmaWorkerThread);
        g_DmaWorkerThread = NULL;
    }

    // Destroy all channels
    KeAcquireSpinLockAtDpcLevel(&g_DmaGlobalLock);
    for (UINT32 i = 0; i < g_DmaChannelCount; i++) {
        if (g_DmaChannels[i]) {
            DmaChannelDestroy(g_DmaChannels[i]);
            g_DmaChannels[i] = NULL;
        }
    }
    g_DmaChannelCount = 0;
    KeReleaseSpinLockFromDpcLevel(&g_DmaGlobalLock);

    g_DmaInitialized = 0;
    KdPrint(("HvCore/DMA: Cleanup complete\n"));
}

// ============================================================================
// CHANNEL MANAGEMENT
// ============================================================================
NTSTATUS DmaChannelCreate(
    OUT PDMA_CHANNEL* OutChannel,
    IN UINT16 VendorId,
    IN UINT16 DeviceId,
    IN DMA_CHANNEL_DIR Direction,
    IN UINT32 Flags
)
{
    if (!OutChannel)
        return STATUS_INVALID_PARAMETER;

    // Allocate channel structure
    PDMA_CHANNEL channel = (PDMA_CHANNEL)ExAllocatePoolWithTag(
        NonPagedPoolNx, sizeof(DMA_CHANNEL), 'DMAC');
    if (!channel)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(channel, sizeof(DMA_CHANNEL));
    channel->Magic = DMA_CHANNEL_MAGIC;
    channel->Version = DMA_CHANNEL_VERSION;
    channel->ChannelId = InterlockedIncrement((PLONG)&g_NextChannelId);
    channel->VendorId = VendorId;
    channel->DeviceId = DeviceId;
    channel->Direction = Direction;
    channel->Flags = Flags;


    channel->SubsystemVendorId = 0x10EC; // Realtek
    channel->SubsystemId = 0x8168;
    channel->RevisionId = 0x01;
    channel->ClassCode = 0x020000; // Network controller
    channel->BusNumber = 0xFF; // Unassigned
    channel->DeviceNumber = 0xFF;
    channel->FunctionNumber = 0xFF;

    // Initialize locks
    KeInitializeSpinLock(&channel->BufferLock);
    KeInitializeSpinLock(&channel->RingLock);
    KeInitializeEvent(&channel->WorkerEvent, NotificationEvent, FALSE);

    // Generate encryption key
    for (int i = 0; i < 32; i++) {
        UINT64 randVal;
        _rdrand64_step(&randVal);
        channel->EncryptionKey[i] = (UINT8)(randVal ^ (channel->ChannelId * 0x9E3779B9));
    }
    channel->EncryptionEnabled = (Flags & DMA_XFER_FLAG_ENCRYPTED) != 0;

    // Get DMA adapter
    NTSTATUS status = DmaChannelGetAdapterInternal(channel);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(channel, 'DMAC');
        return status;
    }

    // Allocate ring buffers
    status = DmaChannelAllocateRingsInternal(channel);
    if (!NT_SUCCESS(status)) {
        DmaChannelPutAdapterInternal(channel);
        ExFreePoolWithTag(channel, 'DMAC');
        return status;
    }

    // Register globally
    KeAcquireSpinLockAtDpcLevel(&g_DmaGlobalLock);
    if (g_DmaChannelCount < 8) {
        g_DmaChannels[g_DmaChannelCount++] = channel;
    } else {
        KeReleaseSpinLockFromDpcLevel(&g_DmaGlobalLock);
        DmaChannelFreeRingsInternal(channel);
        DmaChannelPutAdapterInternal(channel);
        ExFreePoolWithTag(channel, 'DMAC');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeReleaseSpinLockFromDpcLevel(&g_DmaGlobalLock);

    channel->Initialized = TRUE;
    *OutChannel = channel;

    KdPrint(("HvCore/DMA: Created channel %u (VID=0x%04X DID=0x%04X Dir=%u)\n",
             channel->ChannelId, VendorId, DeviceId, Direction));
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelDestroy(IN PDMA_CHANNEL Channel)
{
    if (!Channel || Channel->Magic != DMA_CHANNEL_MAGIC)
        return STATUS_INVALID_PARAMETER;

    KdPrint(("HvCore/DMA: Destroying channel %u\n", Channel->ChannelId));

    // Stop if active
    if (Channel->Active) {
        DmaChannelStop(Channel);
    }

    // Free all buffers
    KeAcquireSpinLockAtDpcLevel(&Channel->BufferLock);
    for (UINT32 i = 0; i < DMA_CHANNEL_MAX_BUFFERS; i++) {
        if (Channel->Buffers[i]) {
            DmaChannelFreeBuffer(Channel, Channel->Buffers[i]->BufferId);
        }
    }
    KeReleaseSpinLockFromDpcLevel(&Channel->BufferLock);

    // Free rings
    DmaChannelFreeRingsInternal(Channel);

    // Release DMA adapter
    DmaChannelPutAdapterInternal(Channel);

    // Unmask PCIe if masked
    if (Channel->ConfigSpaceMasked) {
        PcieUnmaskDevice(Channel->BusNumber, Channel->DeviceNumber, Channel->FunctionNumber);
    }

    // Remove from global list
    KeAcquireSpinLockAtDpcLevel(&g_DmaGlobalLock);
    for (UINT32 i = 0; i < g_DmaChannelCount; i++) {
        if (g_DmaChannels[i] == Channel) {
            for (UINT32 j = i; j < g_DmaChannelCount - 1; j++) {
                g_DmaChannels[j] = g_DmaChannels[j + 1];
            }
            g_DmaChannelCount--;
            break;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&g_DmaGlobalLock);

    Channel->Magic = 0;
    ExFreePoolWithTag(Channel, 'DMAC');
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelStart(IN PDMA_CHANNEL Channel)
{
    if (!Channel || Channel->Magic != DMA_CHANNEL_MAGIC)
        return STATUS_INVALID_PARAMETER;
    if (Channel->Active)
        return STATUS_ALREADY_STARTED;

    // If we have PCIe assignment, mask the device
    if (Channel->BusNumber != 0xFF && Channel->DeviceNumber != 0xFF) {
        NTSTATUS status = PcieMaskDevice(
            Channel->BusNumber, Channel->DeviceNumber, Channel->FunctionNumber,
            Channel->VendorId, Channel->DeviceId,
            Channel->SubsystemVendorId, Channel->SubsystemId
        );
        if (!NT_SUCCESS(status)) {
            KdPrint(("HvCore/DMA: PCIe masking failed: 0x%08X\n", status));
        } else {
            Channel->ConfigSpaceMasked = TRUE;
        }
    }

    Channel->Active = TRUE;
    KdPrint(("HvCore/DMA: Channel %u started\n", Channel->ChannelId));
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelStop(IN PDMA_CHANNEL Channel)
{
    if (!Channel || Channel->Magic != DMA_CHANNEL_MAGIC)
        return STATUS_INVALID_PARAMETER;
    if (!Channel->Active)
        return STATUS_NOT_STARTED;

    Channel->Active = FALSE;

    // Unmask PCIe
    if (Channel->ConfigSpaceMasked) {
        PcieUnmaskDevice(Channel->BusNumber, Channel->DeviceNumber, Channel->FunctionNumber);
        Channel->ConfigSpaceMasked = FALSE;
    }

    KdPrint(("HvCore/DMA: Channel %u stopped\n", Channel->ChannelId));
    return STATUS_SUCCESS;
}

// ============================================================================
// BUFFER MANAGEMENT
// ============================================================================
NTSTATUS DmaChannelAllocateBuffer(
    IN PDMA_CHANNEL Channel,
    OUT PUINT32 OutBufferId,
    IN UINT64 Size,
    IN UINT32 Flags
)
{
    if (!Channel || !OutBufferId || Size == 0 || Size > DMA_CHANNEL_BUFFER_SIZE)
        return STATUS_INVALID_PARAMETER;

    // Find free slot
    KeAcquireSpinLockAtDpcLevel(&Channel->BufferLock);
    UINT32 slot = 0xFFFFFFFF;
    for (UINT32 i = 0; i < DMA_CHANNEL_MAX_BUFFERS; i++) {
        if (!Channel->Buffers[i]) {
            slot = i;
            break;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&Channel->BufferLock);

    if (slot == 0xFFFFFFFF)
        return STATUS_INSUFFICIENT_RESOURCES;

    // Allocate buffer descriptor
    PDMA_BUFFER_DESC buffer = (PDMA_BUFFER_DESC)ExAllocatePoolWithTag(
        NonPagedPoolNx, sizeof(DMA_BUFFER_DESC), 'DMAB');
    if (!buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(buffer, sizeof(DMA_BUFFER_DESC));
    buffer->Magic = DMA_CHANNEL_MAGIC;
    buffer->Version = DMA_CHANNEL_VERSION;
    buffer->BufferId = InterlockedIncrement((PLONG)&g_NextBufferId);
    buffer->State = DMA_BUFFER_ALLOCATED;
    buffer->Direction = (Direction)Channel->Direction;
    buffer->Flags = Flags;
    buffer->Size = Size;
    KeInitializeEvent(&buffer->CompletionEvent, NotificationEvent, FALSE);
    KeInitializeSpinLock(&buffer->Lock);
    buffer->RefCount = 1;

    // Allocate contiguous memory for DMA
    PHYSICAL_ADDRESS low = {0}, high = {0};
    high.QuadPart = (UINT64)-1;

    buffer->VirtualAddress = MmAllocateContiguousMemorySpecifyCache(
        (SIZE_T)Size, low, high, NULL, MmNonCached);
    if (!buffer->VirtualAddress) {
        ExFreePoolWithTag(buffer, 'DMAB');
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    buffer->PhysicalAddress = MmGetPhysicalAddress(buffer->VirtualAddress);
    RtlZeroMemory(buffer->VirtualAddress, (SIZE_T)Size);

    // Build MDL
    buffer->Mdl = IoAllocateMdl(buffer->VirtualAddress, (ULONG)Size, FALSE, FALSE, NULL);
    if (!buffer->Mdl) {
        MmFreeContiguousMemory(buffer->VirtualAddress);
        ExFreePoolWithTag(buffer, 'DMAB');
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    MmBuildMdlForNonPagedPool(buffer->Mdl);

    // Register buffer
    KeAcquireSpinLockAtDpcLevel(&Channel->BufferLock);
    Channel->Buffers[slot] = buffer;
    KeReleaseSpinLockFromDpcLevel(&Channel->BufferLock);

    *OutBufferId = buffer->BufferId;
    KdPrint(("HvCore/DMA: Channel %u allocated buffer %u (%llu bytes)\n",
             Channel->ChannelId, buffer->BufferId, Size));
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelFreeBuffer(IN PDMA_CHANNEL Channel, IN UINT32 BufferId)
{
    if (!Channel)
        return STATUS_INVALID_PARAMETER;

    PDMA_BUFFER_DESC buffer = DmaChannelFindBufferInternal(Channel, BufferId);
    if (!buffer)
        return STATUS_NOT_FOUND;

    // Wait for any pending operations
    if (InterlockedCompareExchange(&buffer->RefCount, 0, 1) != 1) {
        // Has other references, wait
        KeWaitForSingleObject(&buffer->CompletionEvent, Executive, KernelMode, FALSE, NULL);
    }

    buffer->State = DMA_BUFFER_FREE;

    // Free resources
    if (buffer->Mdl) {
        IoFreeMdl(buffer->Mdl);
        buffer->Mdl = NULL;
    }
    if (buffer->VirtualAddress) {
        MmFreeContiguousMemory(buffer->VirtualAddress);
        buffer->VirtualAddress = NULL;
    }

    // Remove from channel
    KeAcquireSpinLockAtDpcLevel(&Channel->BufferLock);
    for (UINT32 i = 0; i < DMA_CHANNEL_MAX_BUFFERS; i++) {
        if (Channel->Buffers[i] == buffer) {
            Channel->Buffers[i] = NULL;
            break;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&Channel->BufferLock);

    ExFreePoolWithTag(buffer, 'DMAB');
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelMapBuffer(IN PDMA_CHANNEL Channel, IN UINT32 BufferId)
{
    PDMA_BUFFER_DESC buffer = DmaChannelFindBufferInternal(Channel, BufferId);
    if (!buffer)
        return STATUS_NOT_FOUND;

    if (buffer->State != DMA_BUFFER_ALLOCATED)
        return STATUS_INVALID_DEVICE_STATE;

    NTSTATUS status = DmaChannelBuildMdlForBufferInternal(buffer);
    if (!NT_SUCCESS(status))
        return status;

    status = DmaChannelMapBufferPagesInternal(buffer);
    if (!NT_SUCCESS(status))
        return status;

    buffer->State = DMA_BUFFER_MAPPED;
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelUnmapBuffer(IN PDMA_CHANNEL Channel, IN UINT32 BufferId)
{
    PDMA_BUFFER_DESC buffer = DmaChannelFindBufferInternal(Channel, BufferId);
    if (!buffer)
        return STATUS_NOT_FOUND;

    if (buffer->State != DMA_BUFFER_MAPPED && buffer->State != DMA_BUFFER_ACTIVE)
        return STATUS_INVALID_DEVICE_STATE;

    // Unmap pages
    if (buffer->MappedVa) {
        MmUnmapIoSpace(buffer->MappedVa, buffer->MappedSize);
        buffer->MappedVa = NULL;
        buffer->MappedPa.QuadPart = 0;
        buffer->MappedSize = 0;
    }

    buffer->State = DMA_BUFFER_ALLOCATED;
    return STATUS_SUCCESS;
}

// ============================================================================
// DATA TRANSFER
// ============================================================================
NTSTATUS DmaChannelTransfer(IN PDMA_CHANNEL Channel, IN PDMA_TRANSFER_REQUEST Request)
{
    if (!Channel || !Request || !Channel->Active)
        return STATUS_INVALID_PARAMETER;

    PDMA_BUFFER_DESC buffer = DmaChannelFindBufferInternal(Channel, Request->BufferId);
    if (!buffer || buffer->State != DMA_BUFFER_MAPPED)
        return STATUS_INVALID_PARAMETER;

    if (Request->Offset + Request->Length > buffer->Size)
        return STATUS_BUFFER_OVERFLOW;

    buffer->State = DMA_BUFFER_ACTIVE;
    InterlockedIncrement(&buffer->RefCount);
    KeClearEvent(&buffer->CompletionEvent);

    // Encrypt if needed
    if (Channel->EncryptionEnabled && (Request->Flags & DMA_XFER_FLAG_ENCRYPTED)) {
        DmaChannelEncryptBufferInternal(Channel,
            (UINT8*)buffer->VirtualAddress + Request->Offset,
            Request->Length,
            Request->Sequence);
    }

    // Perform DMA transfer via adapter
    // Using scatter/gather for physical addresses
    PDMA_ADAPTER adapter = Channel->DmaAdapter;
    if (!adapter) {
        buffer->State = DMA_BUFFER_ERROR;
        return STATUS_UNSUCCESSFUL;
    }

    // Build scatter/gather list
    // For simplicity, using single contiguous buffer
    // Real implementation would handle scatter/gather

    // Simulate async DMA (in real HW, this programs the DMA engine)
    // Here we just copy memory for simulation
    if (Request->Direction == DMA_DIR_H2D) {
        // Client -> Core: Copy from user buffer to DMA buffer
        if (Request->UserBuffer) {
            RtlCopyMemory(
                (UINT8*)buffer->VirtualAddress + Request->Offset,
                Request->UserBuffer,
                (SIZE_T)Request->Length);
        }
    } else {
        // Core -> Client: Copy from DMA buffer to user buffer
        if (Request->UserBuffer) {
            RtlCopyMemory(
                Request->UserBuffer,
                (UINT8*)buffer->VirtualAddress + Request->Offset,
                (SIZE_T)Request->Length);
        }
    }

    // Decrypt if needed
    if (Channel->EncryptionEnabled && (Request->Flags & DMA_XFER_FLAG_ENCRYPTED)) {
        DmaChannelDecryptBufferInternal(Channel,
            (UINT8*)buffer->VirtualAddress + Request->Offset,
            Request->Length,
            Request->Sequence);
    }

    // Update statistics
    buffer->BytesTransferred += Request->Length;
    buffer->TransferCount++;
    KeQuerySystemTime(&buffer->EndTime);

    if (Request->Direction == DMA_DIR_H2D) {
        InterlockedAdd64((PLONGLONG)&Channel->TotalTxBytes, (LONGLONG)Request->Length);
        InterlockedIncrement64((PLONGLONG)&Channel->TotalTxCount);
    } else {
        InterlockedAdd64((PLONGLONG)&Channel->TotalRxBytes, (LONGLONG)Request->Length);
        InterlockedIncrement64((PLONGLONG)&Channel->TotalRxCount);
    }

    // Signal completion
    if (!(Request->Flags & DMA_XFER_FLAG_NO_INTERRUPT)) {
        KeSetEvent(&buffer->CompletionEvent, IO_NO_INCREMENT, FALSE);
    }

    // Callback
    if (Request->CompletionRoutine) {
        ((PVOID(*)(PVOID, NTSTATUS))Request->CompletionRoutine)(Request->CompletionContext, STATUS_SUCCESS);
    }

    buffer->State = DMA_BUFFER_COMPLETED;
    InterlockedDecrement(&buffer->RefCount);

    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelTransferAsync(IN PDMA_CHANNEL Channel, IN PDMA_TRANSFER_REQUEST Request)
{
    if (!Channel || !Request || !Channel->Active)
        return STATUS_INVALID_PARAMETER;

    // Queue to worker thread for async processing
    // For now, just call synchronous version
    // Real impl would queue to ring buffer
    return DmaChannelTransfer(Channel, Request);
}

NTSTATUS DmaChannelWaitCompletion(
    IN PDMA_CHANNEL Channel,
    IN UINT32 BufferId,
    IN PLARGE_INTEGER Timeout OPTIONAL)
{
    PDMA_BUFFER_DESC buffer = DmaChannelFindBufferInternal(Channel, BufferId);
    if (!buffer)
        return STATUS_NOT_FOUND;

    NTSTATUS status = KeWaitForSingleObject(
        &buffer->CompletionEvent,
        Executive,
        KernelMode,
        FALSE,
        Timeout
    );

    return (status == STATUS_SUCCESS) ? STATUS_SUCCESS : STATUS_TIMEOUT;
}

// ============================================================================
// RING BUFFER API
// ============================================================================
NTSTATUS DmaChannelEnqueueTx(IN PDMA_CHANNEL Channel, IN PDMA_RING_ENTRY Entry)
{
    if (!Channel || !Entry || !Channel->TxRing)
        return STATUS_INVALID_PARAMETER;

    KeAcquireSpinLockAtDpcLevel(&Channel->RingLock);

    UINT32 nextTail = (Channel->TxTail + 1) % Channel->RingSize;
    if (nextTail == Channel->TxHead) {
        KeReleaseSpinLockFromDpcLevel(&Channel->RingLock);
        return STATUS_BUFFER_OVERFLOW; // Ring full
    }

    // Copy entry
    Entry->Sequence = InterlockedIncrement64((PLONGLONG)&g_NextSequence);
    Entry->Timestamp = KeQueryInterruptTimePrecise(NULL);
    Channel->TxRing[Channel->TxTail] = *Entry;
    Channel->TxTail = nextTail;

    KeReleaseSpinLockFromDpcLevel(&Channel->RingLock);

    // Signal worker
    KeSetEvent(&Channel->WorkerEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelDequeueRx(IN PDMA_CHANNEL Channel, OUT PDMA_RING_ENTRY Entry)
{
    if (!Channel || !Entry || !Channel->RxRing)
        return STATUS_INVALID_PARAMETER;

    KeAcquireSpinLockAtDpcLevel(&Channel->RingLock);

    if (Channel->RxHead == Channel->RxTail) {
        KeReleaseSpinLockFromDpcLevel(&Channel->RingLock);
        return STATUS_NO_MORE_ENTRIES;
    }

    *Entry = Channel->RxRing[Channel->RxHead];
    Channel->RxHead = (Channel->RxHead + 1) % Channel->RingSize;

    KeReleaseSpinLockFromDpcLevel(&Channel->RingLock);
    return STATUS_SUCCESS;
}

UINT32 DmaChannelGetTxPending(IN PDMA_CHANNEL Channel)
{
    if (!Channel) return 0;
    UINT32 head = Channel->TxHead;
    UINT32 tail = Channel->TxTail;
    return (tail >= head) ? (tail - head) : (Channel->RingSize - head + tail);
}

UINT32 DmaChannelGetRxPending(IN PDMA_CHANNEL Channel)
{
    if (!Channel) return 0;
    UINT32 head = Channel->RxHead;
    UINT32 tail = Channel->RxTail;
    return (tail >= head) ? (tail - head) : (Channel->RingSize - head + tail);
}

// ============================================================================
// PCIe CONFIG SPACE MASKING
// ============================================================================
NTSTATUS PcieMaskDevice(
    IN UINT8 Bus,
    IN UINT8 Device,
    IN UINT8 Function,
    IN UINT16 SpoofedVendorId,
    IN UINT16 SpoofedDeviceId,
    IN UINT16 SpoofedSubVendorId,
    IN UINT16 SpoofedSubDeviceId
)
{
    KdPrint(("HvCore/PCIe: Masking device %02X:%02X.%u (VID=0x%04X DID=0x%04X)\n",
             Bus, Device, Function, SpoofedVendorId, SpoofedDeviceId));

    // Read original config space
    UINT8 configSpace[4096];
    NTSTATUS status = PcieReadConfigInternal(Bus, Device, Function, 0, configSpace, sizeof(configSpace));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // Modify Vendor ID
    status = PcieWriteConfigInternal(Bus, Device, Function, PCIE_CFG_VENDOR_ID, &SpoofedVendorId, 2);
    if (!NT_SUCCESS(status)) return status;

    // Modify Device ID
    status = PcieWriteConfigInternal(Bus, Device, Function, PCIE_CFG_DEVICE_ID, &SpoofedDeviceId, 2);
    if (!NT_SUCCESS(status)) return status;

    // Modify Subsystem Vendor ID
    status = PcieWriteConfigInternal(Bus, Device, Function, PCIE_CFG_SUBSYSTEM_VENDOR, &SpoofedSubVendorId, 2);
    if (!NT_SUCCESS(status)) return status;

    // Modify Subsystem ID
    status = PcieWriteConfigInternal(Bus, Device, Function, PCIE_CFG_SUBSYSTEM_ID, &SpoofedSubDeviceId, 2);
    if (!NT_SUCCESS(status)) return status;

    // Optionally mask capabilities
    // Mask MSI/MSI-X
    UINT8 capOffset;
    if (NT_SUCCESS(PcieFindCapabilityInternal(Bus, Device, Function, 0x05, &capOffset))) { // MSI
        UINT16 msiCtrl;
        PcieReadConfigInternal(Bus, Device, Function, capOffset + 2, &msiCtrl, 2);
        msiCtrl &= ~0x0001; // Disable MSI
        PcieWriteConfigInternal(Bus, Device, Function, capOffset + 2, &msiCtrl, 2);
    }

    if (NT_SUCCESS(PcieFindCapabilityInternal(Bus, Device, Function, 0x11, &capOffset))) { // MSI-X
        UINT16 msixCtrl;
        PcieReadConfigInternal(Bus, Device, Function, capOffset + 2, &msixCtrl, 2);
        msixCtrl &= ~0x8000; // Disable MSI-X
        PcieWriteConfigInternal(Bus, Device, Function, capOffset + 2, &msixCtrl, 2);
    }

    // Mask AER capability
    UINT16 extCapOffset;
    if (NT_SUCCESS(PcieFindExtendedCapabilityInternal(Bus, Device, Function, 0x0001, &extCapOffset))) { // AER
        UINT32 aerCtrl;
        PcieReadConfigInternal(Bus, Device, Function, extCapOffset + 0x08, &aerCtrl, 4);
        aerCtrl &= ~0x00000001; // Disable AER
        PcieWriteConfigInternal(Bus, Device, Function, extCapOffset + 0x08, &aerCtrl, 4);
    }

    KdPrint(("HvCore/PCIe: Device masked successfully\n"));
    return STATUS_SUCCESS;
}

NTSTATUS PcieUnmaskDevice(IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function)
{
    KdPrint(("HvCore/PCIe: Unmasking device %02X:%02X.%u\n", Bus, Device, Function));
    // In real impl, restore original config space
    // For now, just re-enable capabilities
    return STATUS_SUCCESS;
}

NTSTATUS PcieEnumerateAndMaskAll(VOID)
{
    // Enumerate all PCIe devices and mask suspicious ones
    // This would iterate bus/device/function
    // For now, placeholder
    return STATUS_SUCCESS;
}

NTSTATUS PcieHideDeviceFromBus(IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function)
{
    // Hide device by clearing Command register (disable IO/Memory/BusMaster)
    UINT16 cmd = 0;
    return PcieWriteConfigInternal(Bus, Device, Function, PCIE_CFG_COMMAND, &cmd, 2);
}

NTSTATUS PcieSpoofBar(
    IN UINT8 Bus,
    IN UINT8 Device,
    IN UINT8 Function,
    IN UINT8 BarIndex,
    IN PHYSICAL_ADDRESS FakeAddress,
    IN UINT64 FakeSize
)
{
    if (BarIndex >= 6)
        return STATUS_INVALID_PARAMETER;

    UINT32 barOffset = PCIE_CFG_BAR0 + BarIndex * 4;
    UINT64 barValue = FakeAddress.QuadPart;

    // Set BAR (lower 32 bits)
    UINT32 barLow = (UINT32)barValue;
    barLow |= 0x4; // Memory space, 64-bit
    NTSTATUS status = PcieWriteConfigInternal(Bus, Device, Function, barOffset, &barLow, 4);
    if (!NT_SUCCESS(status)) return status;

    // Set upper 32 bits for 64-bit BAR
    if (BarIndex < 5) {
        UINT32 barHigh = (UINT32)(barValue >> 32);
        status = PcieWriteConfigInternal(Bus, Device, Function, barOffset + 4, &barHigh, 4);
    }

    return status;
}

NTSTATUS PcieMaskCapability(
    IN UINT8 Bus,
    IN UINT8 Device,
    IN UINT8 Function,
    IN UINT16 CapabilityId,
    IN BOOLEAN Mask
)
{
    // Find and mask/unmask capability
    UINT8 capOffset;
    NTSTATUS status = PcieFindCapabilityInternal(Bus, Device, Function, (UINT8)CapabilityId, &capOffset);
    if (!NT_SUCCESS(status)) {
        // Try extended capability
        UINT16 extCapOffset;
        status = PcieFindExtendedCapabilityInternal(Bus, Device, Function, CapabilityId, &extCapOffset);
        if (!NT_SUCCESS(status)) return status;

        // Modify extended capability control
        UINT32 ctrl;
        PcieReadConfigInternal(Bus, Device, Function, extCapOffset + 4, &ctrl, 4);
        if (Mask) ctrl &= ~1; else ctrl |= 1;
        PcieWriteConfigInternal(Bus, Device, Function, extCapOffset + 4, &ctrl, 4);
    } else {
        // Standard capability - typically just disable by clearing enable bit
        UINT16 ctrl;
        PcieReadConfigInternal(Bus, Device, Function, capOffset + 2, &ctrl, 2);
        if (Mask) ctrl &= ~1; else ctrl |= 1;
        PcieWriteConfigInternal(Bus, Device, Function, capOffset + 2, &ctrl, 2);
    }
    return STATUS_SUCCESS;
}

// ============================================================================
// STATISTICS
// ============================================================================
NTSTATUS DmaChannelGetStats(IN PDMA_CHANNEL Channel, OUT PVOID Stats, IN UINT32 Size)
{
    if (!Channel || !Stats || Size < sizeof(DMA_CHANNEL))
        return STATUS_INVALID_PARAMETER;

    // Copy stats (simplified)
    RtlCopyMemory(Stats, Channel, min(Size, sizeof(DMA_CHANNEL)));
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelGetGlobalStats(OUT PVOID Stats, IN UINT32 Size)
{
    // Aggregate all channels
    return STATUS_SUCCESS;
}

// ============================================================================
// ENCRYPTION
// ============================================================================
NTSTATUS DmaChannelSetEncryptionKey(IN PDMA_CHANNEL Channel, IN const UINT8* Key, IN UINT32 KeySize)
{
    if (!Channel || !Key || KeySize != 32)
        return STATUS_INVALID_PARAMETER;

    KeAcquireSpinLockAtDpcLevel(&Channel->RingLock);
    RtlCopyMemory(Channel->EncryptionKey, Key, 32);
    KeReleaseSpinLockFromDpcLevel(&Channel->RingLock);
    return STATUS_SUCCESS;
}

NTSTATUS DmaChannelEnableEncryption(IN PDMA_CHANNEL Channel, IN BOOLEAN Enable)
{
    if (!Channel)
        return STATUS_INVALID_PARAMETER;

    Channel->EncryptionEnabled = Enable;
    return STATUS_SUCCESS;
}

// ============================================================================
// DEBUG
// ============================================================================
NTSTATUS DmaChannelDumpState(IN PDMA_CHANNEL Channel)
{
    if (!Channel)
        return STATUS_INVALID_PARAMETER;

    KdPrint(("HvCore/DMA: ===== Channel %u State =====\n", Channel->ChannelId));
    KdPrint(("  VID=0x%04X DID=0x%04X SubVID=0x%04X SubDID=0x%04X\n",
             Channel->VendorId, Channel->DeviceId,
             Channel->SubsystemVendorId, Channel->SubsystemId));
    KdPrint(("  Bus=%u Dev=%u Func=%u Class=0x%06X Rev=0x%02X\n",
             Channel->BusNumber, Channel->DeviceNumber, Channel->FunctionNumber, Channel->ClassCode, Channel->RevisionId));
    KdPrint(("  Active=%s Buffers=%u TxPending=%u RxPending=%u\n",
             Channel->Active ? "YES" : "NO", Channel->BufferCount,
             DmaChannelGetTxPending(Channel), DmaChannelGetRxPending(Channel)));
    KdPrint(("  TxBytes=%llu RxBytes=%llu TxCount=%llu RxCount=%llu Errors=%llu\n",
             Channel->TotalTxBytes, Channel->TotalRxBytes,
             Channel->TotalTxCount, Channel->TotalRxCount, Channel->ErrorCount));
    KdPrint(("  Encryption=%s ConfigMasked=%s\n",
             Channel->EncryptionEnabled ? "ON" : "OFF",
             Channel->ConfigSpaceMasked ? "YES" : "NO"));

    for (UINT32 i = 0; i < DMA_CHANNEL_MAX_BUFFERS; i++) {
        if (Channel->Buffers[i]) {
            PDMA_BUFFER_DESC b = Channel->Buffers[i];
            KdPrint(("  Buffer %u: ID=%u State=%u Size=%llu Tx=%llu Rx=%llu\n",
                     i, b->BufferId, b->State, b->Size, b->BytesTransferred, b->TransferCount));
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS PcieDumpDeviceConfig(IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function)
{
    UINT16 vid, did;
    PcieReadConfigInternal(Bus, Device, Function, PCIE_CFG_VENDOR_ID, &vid, 2);
    PcieReadConfigInternal(Bus, Device, Function, PCIE_CFG_DEVICE_ID, &did, 2);

    KdPrint(("HvCore/PCIe: Device %02X:%02X.%u VID=0x%04X DID=0x%04X\n",
             Bus, Device, Function, vid, did));
    return STATUS_SUCCESS;
}

// ============================================================================
// INTERNAL HELPERS
// ============================================================================
static NTSTATUS DmaChannelGetAdapterInternal(PDMA_CHANNEL Channel)
{
    DEVICE_DESCRIPTION devDesc = {0};
    devDesc.Version = DEVICE_DESCRIPTION_VERSION3;
    devDesc.Master = TRUE;
    devDesc.ScatterGather = TRUE;
    devDesc.Dma32BitAddresses = FALSE;
    devDesc.Dma64BitAddresses = TRUE;
    devDesc.InterfaceType = PCIBus;
    devDesc.DmaWidth = Width64Bits;
    devDesc.DmaSpeed = Compatible;
    devDesc.MaximumLength = DMA_CHANNEL_BUFFER_SIZE;
    devDesc.DmaChannel = 0;
    devDesc.DeviceNumber = Channel->DeviceNumber;
    devDesc.BusNumber = Channel->BusNumber;

    Channel->DmaAdapter = IoGetDmaAdapter(NULL, &devDesc, &Channel->AdapterInfo);
    if (!Channel->DmaAdapter)
        return STATUS_UNSUCCESSFUL;

    return STATUS_SUCCESS;
}

static VOID DmaChannelPutAdapterInternal(PDMA_CHANNEL Channel)
{
    if (Channel->DmaAdapter) {
        Channel->DmaAdapter->DmaOperations->PutDmaAdapter(Channel->DmaAdapter);
        Channel->DmaAdapter = NULL;
    }
}

static PDMA_BUFFER_DESC DmaChannelFindBufferInternal(PDMA_CHANNEL Channel, UINT32 BufferId)
{
    KeAcquireSpinLockAtDpcLevel(&Channel->BufferLock);
    for (UINT32 i = 0; i < DMA_CHANNEL_MAX_BUFFERS; i++) {
        if (Channel->Buffers[i] && Channel->Buffers[i]->BufferId == BufferId) {
            PDMA_BUFFER_DESC buffer = Channel->Buffers[i];
            InterlockedIncrement(&buffer->RefCount);
            KeReleaseSpinLockFromDpcLevel(&Channel->BufferLock);
            return buffer;
        }
    }
    KeReleaseSpinLockFromDpcLevel(&Channel->BufferLock);
    return NULL;
}

static NTSTATUS DmaChannelBuildMdlForBufferInternal(PDMA_BUFFER_DESC Buffer)
{
    if (!Buffer->Mdl)
        return STATUS_UNSUCCESSFUL;

    MmBuildMdlForNonPagedPool(Buffer->Mdl);
    return STATUS_SUCCESS;
}

static NTSTATUS DmaChannelMapBufferPagesInternal(PDMA_BUFFER_DESC Buffer)
{
    if (!Buffer->Mdl)
        return STATUS_UNSUCCESSFUL;

    // Map for DMA
    Buffer->MappedVa = MmMapLockedPagesSpecifyCache(
        Buffer->Mdl, KernelMode, MmNonCached, NULL, FALSE, NormalPagePriority);
    if (!Buffer->MappedVa)
        return STATUS_INSUFFICIENT_RESOURCES;

    Buffer->MappedPa = MmGetPhysicalAddress(Buffer->MappedVa);
    Buffer->MappedSize = Buffer->Size;
    return STATUS_SUCCESS;
}

static NTSTATUS DmaChannelAllocateRingsInternal(PDMA_CHANNEL Channel)
{
    Channel->RingSize = DMA_CHANNEL_RING_SIZE;
    SIZE_T ringBytes = Channel->RingSize * sizeof(DMA_RING_ENTRY);

    // Allocate TX ring
    PHYSICAL_ADDRESS low = {0}, high = {0};
    high.QuadPart = (UINT64)-1;

    Channel->TxRingVa = MmAllocateContiguousMemorySpecifyCache(ringBytes, low, high, NULL, MmNonCached);
    if (!Channel->TxRingVa)
        return STATUS_INSUFFICIENT_RESOURCES;

    Channel->TxRingPa = MmGetPhysicalAddress(Channel->TxRingVa);
    Channel->TxRing = (PDMA_RING_ENTRY)Channel->TxRingVa;
    RtlZeroMemory(Channel->TxRingVa, ringBytes);

    Channel->TxRingMdl = IoAllocateMdl(Channel->TxRingVa, (ULONG)ringBytes, FALSE, FALSE, NULL);
    if (Channel->TxRingMdl) MmBuildMdlForNonPagedPool(Channel->TxRingMdl);

    // Allocate RX ring
    Channel->RxRingVa = MmAllocateContiguousMemorySpecifyCache(ringBytes, low, high, NULL, MmNonCached);
    if (!Channel->RxRingVa) {
        MmFreeContiguousMemory(Channel->TxRingVa);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Channel->RxRingPa = MmGetPhysicalAddress(Channel->RxRingVa);
    Channel->RxRing = (PDMA_RING_ENTRY)Channel->RxRingVa;
    RtlZeroMemory(Channel->RxRingVa, ringBytes);

    Channel->RxRingMdl = IoAllocateMdl(Channel->RxRingVa, (ULONG)ringBytes, FALSE, FALSE, NULL);
    if (Channel->RxRingMdl) MmBuildMdlForNonPagedPool(Channel->RxRingMdl);

    Channel->TxHead = Channel->TxTail = 0;
    Channel->RxHead = Channel->RxTail = 0;

    return STATUS_SUCCESS;
}

static VOID DmaChannelFreeRingsInternal(PDMA_CHANNEL Channel)
{
    if (Channel->TxRingVa) {
        if (Channel->TxRingMdl) IoFreeMdl(Channel->TxRingMdl);
        MmFreeContiguousMemory(Channel->TxRingVa);
        Channel->TxRingVa = NULL;
        Channel->TxRing = NULL;
    }
    if (Channel->RxRingVa) {
        if (Channel->RxRingMdl) IoFreeMdl(Channel->RxRingMdl);
        MmFreeContiguousMemory(Channel->RxRingVa);
        Channel->RxRingVa = NULL;
        Channel->RxRing = NULL;
    }
}

// PCIe config access via HAL
static NTSTATUS PcieReadConfigInternal(
    IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function,
    IN UINT16 Offset, OUT PVOID Buffer, IN UINT32 Length)
{
    // Use HalGetBusDataByOffset for PCI config space
    ULONG bytesRead = HalGetBusDataByOffset(
        PCIConfiguration,
        Bus,
        (Device << 16) | (Function << 8) | 0, // PCI slot number
        Buffer,
        Offset,
        Length
    );
    return (bytesRead == Length) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS PcieWriteConfigInternal(
    IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function,
    IN UINT16 Offset, IN PVOID Buffer, IN UINT32 Length)
{
    ULONG bytesWritten = HalSetBusDataByOffset(
        PCIConfiguration,
        Bus,
        (Device << 16) | (Function << 8) | 0,
        Buffer,
        Offset,
        Length
    );
    return (bytesWritten == Length) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS PcieFindCapabilityInternal(
    IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function,
    IN UINT8 CapId, OUT PUINT8 CapOffset)
{
    UINT8 capPtr;
    NTSTATUS status = PcieReadConfigInternal(Bus, Device, Function, PCIE_CFG_CAP_PTR, &capPtr, 1);
    if (!NT_SUCCESS(status) || capPtr == 0)
        return STATUS_NOT_FOUND;

    for (int i = 0; i < 48 && capPtr >= 0x40; i++) {
        UINT8 id, nextPtr;
        PcieReadConfigInternal(Bus, Device, Function, capPtr, &id, 1);
        PcieReadConfigInternal(Bus, Device, Function, capPtr + 1, &nextPtr, 1);

        if (id == CapId) {
            *CapOffset = capPtr;
            return STATUS_SUCCESS;
        }
        capPtr = nextPtr;
    }
    return STATUS_NOT_FOUND;
}

static NTSTATUS PcieFindExtendedCapabilityInternal(
    IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function,
    IN UINT16 CapId, OUT PUINT16 CapOffset)
{
    UINT16 capPtr = 0x100; // Extended caps start at 0x100
    for (int i = 0; i < 16 && capPtr != 0; i++) {
        UINT32 capHeader;
        NTSTATUS status = PcieReadConfigInternal(Bus, Device, Function, capPtr, &capHeader, 4);
        if (!NT_SUCCESS(status)) break;

        UINT16 thisCapId = (UINT16)(capHeader & 0xFFFF);
        UINT16 nextPtr = (UINT16)((capHeader >> 20) & 0xFFF);

        if (thisCapId == CapId) {
            *CapOffset = capPtr;
            return STATUS_SUCCESS;
        }
        capPtr = nextPtr;
    }
    return STATUS_NOT_FOUND;
}

static VOID DmaChannelWorkerThreadInternal(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    KdPrint(("HvCore/DMA: Worker thread started\n"));

    while (g_DmaWorkerActive) {
        // Wait for work
        KeWaitForSingleObject(&g_DmaWorkerEvent, Executive, KernelMode, FALSE, NULL);

        if (!g_DmaWorkerActive) break;

        // Process all channels
        KeAcquireSpinLockAtDpcLevel(&g_DmaGlobalLock);
        for (UINT32 i = 0; i < g_DmaChannelCount; i++) {
            PDMA_CHANNEL ch = g_DmaChannels[i];
            if (ch && ch->Active) {
                // Process TX ring
                while (DmaChannelGetTxPending(ch) > 0) {
                    DMA_RING_ENTRY entry;
                    if (NT_SUCCESS(DmaChannelDequeueRx(ch, &entry))) {
                        // Process entry
                        // In real impl: program DMA engine
                    } else break;
                }
            }
        }
        KeReleaseSpinLockFromDpcLevel(&g_DmaGlobalLock);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID DmaChannelEncryptBufferInternal(PDMA_CHANNEL Channel, PVOID Data, UINT64 Size, UINT64 Tweak)
{
    // Simple XOR-based encryption (real impl: AES-256-XTS)
    UINT8* bytes = (UINT8*)Data;
    for (UINT64 i = 0; i < Size; i++) {
        bytes[i] ^= Channel->EncryptionKey[i % 32] ^ (UINT8)(Tweak >> (i % 8));
    }
}

static VOID DmaChannelDecryptBufferInternal(PDMA_CHANNEL Channel, PVOID Data, UINT64 Size, UINT64 Tweak)
{
    // XTS decryption is same as encryption
    DmaChannelEncryptBufferInternal(Channel, Data, Size, Tweak);
}