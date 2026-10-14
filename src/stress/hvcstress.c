// ============================================================================
// hvcstress.c — userspace load generator for the Hv-1 soak bisect harness.
//
// Spawns CPU/memory/disk workers for a fixed duration or until a named event
// is signaled.  Designed to be started/stopped by PowerShell; no privilege
// required beyond normal user rights for disk writes to TEMP.
// ============================================================================
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HVS_VERSION 1
#define HVS_MAX_THREADS 64

#define WORK_MEM_BLOCK (16 * 1024 * 1024ULL)   // 16 MiB per memory thread
#define WORK_DISK_FILE (64 * 1024 * 1024ULL)   // 64 MiB per disk thread
#define WORK_DISK_BLOCK 4096

typedef struct _HVS_CONTEXT {
    volatile LONG Stop;
    DWORD ThreadIndex;
    DWORD Type;          // 1=cpu, 2=mem, 3=disk
    DWORD Seed;
    HANDLE Event;
    WCHAR DiskPath[MAX_PATH];
} HVS_CONTEXT, *PHVS_CONTEXT;

static volatile LONG g_TotalOps = 0;

static unsigned __int64 CpuWork(DWORD seed)
{
    unsigned __int64 x = 0x123456789ABCDEF0ULL ^ seed;
    for (int i = 0; i < 100000; i++) {
        x ^= x >> 7;
        x *= 0x100000001B3ULL;       // Knuth multiplicative hash step
        x += i * 0x9E3779B97F4A7C15ULL;
    }
    return x;
}

static DWORD WINAPI CpuWorker(LPVOID arg)
{
    PHVS_CONTEXT ctx = (PHVS_CONTEXT)arg;
    DWORD seed = ctx->Seed;
    while (!ctx->Stop) {
        (void)CpuWork(seed);
        seed++;
        InterlockedIncrement(&g_TotalOps);
    }
    return 0;
}

static DWORD WINAPI MemWorker(LPVOID arg)
{
    PHVS_CONTEXT ctx = (PHVS_CONTEXT)arg;
    BYTE* buf = (BYTE*)VirtualAlloc(NULL, WORK_MEM_BLOCK,
                                    MEM_COMMIT | MEM_RESERVE,
                                    PAGE_READWRITE);
    if (!buf) return 1;

    DWORD seed = ctx->Seed;
    SIZE_T n = (SIZE_T)WORK_MEM_BLOCK;
    while (!ctx->Stop) {
        for (SIZE_T i = 0; i < n; i += 4096) {
            buf[i] = (BYTE)(seed ^ (i >> 12));
        }
        for (SIZE_T i = 0; i < n; i += 4096) {
            seed += buf[i];
        }
        InterlockedIncrement(&g_TotalOps);
        Sleep(1);
    }

    VirtualFree(buf, 0, MEM_RELEASE);
    return 0;
}

static DWORD WINAPI DiskWorker(LPVOID arg)
{
    PHVS_CONTEXT ctx = (PHVS_CONTEXT)arg;
    WCHAR path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%s\\hvcstress_disk_%u.tmp",
               ctx->DiskPath, ctx->ThreadIndex);

    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                              CREATE_ALWAYS,
                              FILE_FLAG_DELETE_ON_CLOSE,
                              NULL);
    if (file == INVALID_HANDLE_VALUE) return 1;

    BYTE* buf = (BYTE*)VirtualAlloc(NULL, WORK_DISK_BLOCK,
                                    MEM_COMMIT | MEM_RESERVE,
                                    PAGE_READWRITE);
    if (!buf) {
        CloseHandle(file);
        return 1;
    }

    DWORD seed = ctx->Seed;
    LARGE_INTEGER offset;
    DWORD blocks = (DWORD)(WORK_DISK_FILE / WORK_DISK_BLOCK);

    // Fill the file once.
    for (DWORD i = 0; i < blocks; i++) {
        for (DWORD j = 0; j < WORK_DISK_BLOCK; j++) {
            buf[j] = (BYTE)(seed + j + i);
        }
        DWORD written = 0;
        if (!WriteFile(file, buf, WORK_DISK_BLOCK, &written, NULL) ||
            written != WORK_DISK_BLOCK) {
            break;
        }
    }

    // Random read/write loop.
    while (!ctx->Stop) {
        DWORD b = (DWORD)(seed % blocks);
        offset.QuadPart = (LONGLONG)b * WORK_DISK_BLOCK;
        if (SetFilePointerEx(file, offset, NULL, FILE_BEGIN)) {
            DWORD n = 0;
            ReadFile(file, buf, WORK_DISK_BLOCK, &n, NULL);
            for (DWORD j = 0; j < WORK_DISK_BLOCK; j++) {
                buf[j] = (BYTE)(buf[j] ^ (seed >> (j & 31)));
            }
            SetFilePointerEx(file, offset, NULL, FILE_BEGIN);
            WriteFile(file, buf, WORK_DISK_BLOCK, &n, NULL);
        }
        seed = (DWORD)CpuWork(seed);
        InterlockedIncrement(&g_TotalOps);
        Sleep(1);
    }

    VirtualFree(buf, 0, MEM_RELEASE);
    CloseHandle(file);
    return 0;
}

static void PrintUsage(const wchar_t* prog)
{
    fwprintf(stderr,
        L"Usage: %s [options]\n"
        L"  --cpu <n>          CPU worker threads (default 0)\n"
        L"  --mem <n>          memory worker threads (default 0)\n"
        L"  --disk <n>         disk worker threads (default 0)\n"
        L"  --duration <s>     run for N seconds (default 0 = forever)\n"
        L"  --stop-event <n>   stop when named event is signaled\n"
        L"  --disk-path <dir>  directory for disk files (default TEMP)\n"
        L"  --quiet            suppress progress output\n",
        prog);
}

int wmain(int argc, wchar_t* argv[])
{
    int cpu = 0, mem = 0, disk = 0;
    int durationSec = 0;
    const wchar_t* stopEventName = NULL;
    const wchar_t* diskPath = NULL;
    int quiet = 0;

    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--cpu") == 0 && i + 1 < argc) {
            cpu = _wtoi(argv[++i]);
        } else if (_wcsicmp(argv[i], L"--mem") == 0 && i + 1 < argc) {
            mem = _wtoi(argv[++i]);
        } else if (_wcsicmp(argv[i], L"--disk") == 0 && i + 1 < argc) {
            disk = _wtoi(argv[++i]);
        } else if (_wcsicmp(argv[i], L"--duration") == 0 && i + 1 < argc) {
            durationSec = _wtoi(argv[++i]);
        } else if (_wcsicmp(argv[i], L"--stop-event") == 0 && i + 1 < argc) {
            stopEventName = argv[++i];
        } else if (_wcsicmp(argv[i], L"--disk-path") == 0 && i + 1 < argc) {
            diskPath = argv[++i];
        } else if (_wcsicmp(argv[i], L"--quiet") == 0) {
            quiet = 1;
        } else if (_wcsicmp(argv[i], L"--help") == 0 ||
                   _wcsicmp(argv[i], L"-h") == 0) {
            PrintUsage(argv[0]);
            return 0;
        } else {
            fwprintf(stderr, L"unknown option: %s\n", argv[i]);
            PrintUsage(argv[0]);
            return 1;
        }
    }

    int total = cpu + mem + disk;
    if (total <= 0) {
        fwprintf(stderr, L"at least one worker required\n");
        PrintUsage(argv[0]);
        return 1;
    }
    if (total > HVS_MAX_THREADS) {
        fwprintf(stderr, L"max %d threads\n", HVS_MAX_THREADS);
        return 1;
    }

    WCHAR tempPath[MAX_PATH];
    if (diskPath) {
        wcsncpy(tempPath, diskPath, MAX_PATH - 1);
        tempPath[MAX_PATH - 1] = L'\0';
    } else {
        DWORD n = GetTempPathW(MAX_PATH, tempPath);
        if (n == 0 || n >= MAX_PATH) {
            wcscpy(tempPath, L"C:\\temp");
        }
    }

    HANDLE stopEvent = NULL;
    if (stopEventName) {
        WCHAR globalName[MAX_PATH];
        _snwprintf(globalName, MAX_PATH, L"Global\\%s", stopEventName);
        stopEvent = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, globalName);
        if (!stopEvent) {
            stopEvent = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, stopEventName);
        }
        if (!stopEvent) {
            fwprintf(stderr, L"failed to open stop event '%s' (gle=%lu)\n",
                     stopEventName, GetLastError());
            return 1;
        }
        if (!quiet) {
            wprintf(L"opened stop event handle=%p\n", stopEvent);
        }
    }

    HVS_CONTEXT contexts[HVS_MAX_THREADS];
    HANDLE threads[HVS_MAX_THREADS];
    memset(contexts, 0, sizeof(contexts));
    memset(threads, 0, sizeof(threads));

    int idx = 0;
    for (int i = 0; i < cpu; i++, idx++) {
        contexts[idx].ThreadIndex = idx;
        contexts[idx].Type = 1;
        contexts[idx].Seed = (DWORD)(GetTickCount() ^ idx);
        contexts[idx].Stop = 0;
        threads[idx] = CreateThread(NULL, 0, CpuWorker, &contexts[idx], 0, NULL);
    }
    for (int i = 0; i < mem; i++, idx++) {
        contexts[idx].ThreadIndex = idx;
        contexts[idx].Type = 2;
        contexts[idx].Seed = (DWORD)(GetTickCount() ^ idx);
        contexts[idx].Stop = 0;
        threads[idx] = CreateThread(NULL, 0, MemWorker, &contexts[idx], 0, NULL);
    }
    for (int i = 0; i < disk; i++, idx++) {
        contexts[idx].ThreadIndex = idx;
        contexts[idx].Type = 3;
        contexts[idx].Seed = (DWORD)(GetTickCount() ^ idx);
        contexts[idx].Stop = 0;
        wcsncpy(contexts[idx].DiskPath, tempPath, MAX_PATH - 1);
        contexts[idx].DiskPath[MAX_PATH - 1] = L'\0';
        threads[idx] = CreateThread(NULL, 0, DiskWorker, &contexts[idx], 0, NULL);
    }

    if (!quiet) {
        wprintf(L"hvcstress v%d: cpu=%d mem=%d disk=%d duration=%ds path=%s\n",
                HVS_VERSION, cpu, mem, disk, durationSec, tempPath);
    }

    DWORD start = GetTickCount();
    DWORD deadline = durationSec > 0 ? start + (DWORD)durationSec * 1000 : 0;
    LONG lastOps = 0;
    DWORD lastReport = start;

    for (;;) {
        DWORD now = GetTickCount();
        if (durationSec > 0 && (int)(now - deadline) >= 0) break;

        if (stopEvent) {
            if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) break;
        }

        Sleep(500);

        if (!quiet && (now - lastReport) >= 5000) {
            LONG ops = InterlockedCompareExchange(&g_TotalOps, 0, 0);
            wprintf(L"ops=%lu delta=%ld elapsed=%lus\n",
                    (ULONG)ops, (LONG)(ops - lastOps),
                    (ULONG)((now - start) / 1000));
            lastOps = ops;
            lastReport = now;
        }
    }

    for (int i = 0; i < idx; i++) {
        contexts[i].Stop = 1;
    }

    // Disk workers need I/O to complete; give them a moment.
    if (disk > 0) Sleep(500);

    WaitForMultipleObjects(idx, threads, TRUE, 5000);
    for (int i = 0; i < idx; i++) CloseHandle(threads[i]);
    if (stopEvent) CloseHandle(stopEvent);

    LONG ops = InterlockedCompareExchange(&g_TotalOps, 0, 0);
    if (!quiet) {
        wprintf(L"hvcstress done: total_ops=%lu duration=%lus\n",
                (ULONG)ops, (ULONG)((GetTickCount() - start) / 1000));
    }
    return 0;
}
