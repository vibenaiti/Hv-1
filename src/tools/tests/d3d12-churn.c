// d3d12-churn.c — carga 3D sintetica p/ T1 (Adendo 8): churn de memoria fisica
// via dxgmms2 sem jogo/Vanguard. Cria device D3D12, loop: aloca committed
// resources grandes, grava, executa command list, libera. Windowless.
// Uso: d3d12-churn.exe <minutos> [mb_por_ciclo]
#include <windows.h>
#include <initguid.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdio.h>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

int main(int argc, char** argv)
{
    int minutes = (argc > 1) ? atoi(argv[1]) : 15;
    UINT64 mbPerCycle = (argc > 2) ? (UINT64)atoi(argv[2]) : 512;
    HRESULT hr;
    ID3D12Device* dev = NULL;
    ID3D12CommandQueue* queue = NULL;
    ID3D12CommandAllocator* alloc = NULL;
    ID3D12GraphicsCommandList* list = NULL;
    ID3D12Fence* fence = NULL;
    HANDLE fenceEvt = NULL;
    UINT64 fenceVal = 0;
    DWORD end;
    UINT64 cycles = 0;

    hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device,
                           (void**)&dev);
    setvbuf(stdout, NULL, _IONBF, 0);  // sem buffer: log sobrevive a crash/freeze
    if (FAILED(hr)) { printf("device fail 0x%lx\n", hr); return 1; }
    printf("device ok\n");

    {
        D3D12_COMMAND_QUEUE_DESC qd = {0};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        hr = dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue,
                                             (void**)&queue);
        if (FAILED(hr)) { printf("queue fail\n"); return 1; }
    }
    hr = dev->lpVtbl->CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             &IID_ID3D12CommandAllocator,
                                             (void**)&alloc);
    if (FAILED(hr)) { printf("alloc fail\n"); return 1; }
    hr = dev->lpVtbl->CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                        alloc, NULL,
                                        &IID_ID3D12GraphicsCommandList,
                                        (void**)&list);
    if (FAILED(hr)) { printf("list fail\n"); return 1; }
    list->lpVtbl->Close(list);
    hr = dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE,
                                  &IID_ID3D12Fence, (void**)&fence);
    fenceEvt = CreateEventW(NULL, FALSE, FALSE, NULL);

    end = GetTickCount() + (DWORD)minutes * 60 * 1000;
    printf("churn start: %d min, %llu MB/ciclo\n", minutes, mbPerCycle);

    while ((LONG)(end - GetTickCount()) > 0) {
        // 8 buffers de mbPerCycle/8 cada = mbPerCycle MB por ciclo
        ID3D12Resource* bufs[8] = {0};
        UINT64 sz = (mbPerCycle / 8) * 1024 * 1024;
        int i;
        for (i = 0; i < 8; i++) {
            D3D12_HEAP_PROPERTIES hp = {0};
            D3D12_RESOURCE_DESC rd = {0};
            hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rd.Width = sz;
            rd.Height = 1;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.SampleDesc.Count = 1;
            rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            hr = dev->lpVtbl->CreateCommittedResource(
                dev, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                &IID_ID3D12Resource, (void**)&bufs[i]);
            if (FAILED(hr)) { printf("res fail ciclo %llu\n", cycles); break; }
        }
        alloc->lpVtbl->Reset(alloc);
        list->lpVtbl->Reset(list, alloc, NULL);
        list->lpVtbl->Close(list);
        {
            ID3D12CommandList* ls[1] = { (ID3D12CommandList*)list };
            queue->lpVtbl->ExecuteCommandLists(queue, 1, ls);
        }
        fenceVal++;
        queue->lpVtbl->Signal(queue, fence, fenceVal);
        if (fence->lpVtbl->GetCompletedValue(fence) < fenceVal) {
            fence->lpVtbl->SetEventOnCompletion(fence, fenceVal, fenceEvt);
            WaitForSingleObject(fenceEvt, 10000);
        }
        for (i = 0; i < 8; i++)
            if (bufs[i]) bufs[i]->lpVtbl->Release(bufs[i]);
        cycles++;
        if ((cycles & 0xF) == 0)
            printf("ciclo %llu (%llu MB churn total)\n",
                   cycles, cycles * mbPerCycle);
    }
    printf("churn end: %llu ciclos, %llu MB\n", cycles, cycles * mbPerCycle);
    return 0;
}
