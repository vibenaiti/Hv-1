// hvctl.cpp — controle do HvCore.sys: start | stop | status
// Build: ver build-stageB.bat. Contrato espelhado de hvcore/inc/hvcore.h.
#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include "../netspoof/ns_control.h"
#include "../macspoof/ms_control.h"
#include <iphlpapi.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cctype>
#include "hv_abi_shared.h"
// ---------------------------------------------------------------------------
// TacticalCmd — Sprint 28 Tactical Response Module
// Uses shared ABI header (hv_abi_shared.h) for kernel/user ABI consistency
// ---------------------------------------------------------------------------
static int TacticalCmd(int argc, char** argv) {
    printf("[DEBUG] TacticalCmd started\n");
    if (argc < 2) {
        printf("uso: hvctl tactical scanner|fingerprint|stage|decoy|fastpath|priority|state\n"); return 1;
    }
    HANDLE h = CreateFileW(L"\\\\.\\HvCoreCtl", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        printf("ERRO HvCoreCtl gle=%lu (servico HvCore carregado? sc start HvCore)\n", GetLastError());
        return 1;
    }
    printf("[DEBUG] Handle opened\n");
    DWORD ret = 0; int rc = 0;
    const char* sub = argv[1];

    if (!strcmp(sub, "scanner")) {
        if (argc < 3) { printf("uso: hvctl tactical scanner config|start|stop|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "config")) {
            HV_SCANNER_CONFIG cfg = {0};
            cfg.Magic = HV_TACTICAL_MAGIC;
            cfg.Version = HV_TACTICAL_VERSION;
            cfg.IntervalMs = argc >= 4 ? atoi(argv[3]) : 100;
            cfg.MetricsMask = HV_SCAN_METRIC_ALL;
            cfg.SampleWindowSize = 100;
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG, &cfg, sizeof(cfg), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] scanner config gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] scanner config: Interval=%u Mask=0x%llX\n", cfg.IntervalMs, cfg.MetricsMask); }
        } else if (!strcmp(argv[2], "start")) {
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] scanner start gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] scanner started\n"); }
        } else if (!strcmp(argv[2], "stop")) {
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG, nullptr, 0, nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] scanner stop gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] scanner stopped\n"); }
        } else if (!strcmp(argv[2], "state")) {
            HV_SCANNER_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_SCANNER_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] scanner state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Scanner State:\n");
                printf("  Magic=0x%08X Version=%u Active=%u IntervalMs=%u MetricsMask=0x%llX\n",
                       state.Magic, state.Version, state.Active, state.IntervalMs, state.MetricsMask);
                printf("  TotalScans=%llu Dropped=%u HistoryHead=%u HistoryCount=%u\n",
                       state.TotalScans, state.DroppedScans, state.HistoryHead, state.HistoryCount);
            }
        } else { printf("subcomando scanner invalido: %s\n", argv[2]); rc = 1; }
    }
    // Fingerprint
    else if (!strcmp(sub, "fingerprint")) {
        if (argc < 3) { printf("uso: hvctl tactical fingerprint add|remove|clear|match|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "add")) {
            if (argc < 4) { printf("uso: hvctl tactical fingerprint add <type>\n"); rc = 1; }
            else {
                HV_THREAT_FINGERPRINT fp = {0};
                fp.Magic = HV_TACTICAL_MAGIC;
                fp.Version = HV_TACTICAL_VERSION;
                fp.Enabled = TRUE;
                if (!strcmp(argv[3], "memory_scan")) fp.Type = HV_FINGERPRINT_TYPE_MEMORY_SCAN;
                else if (!strcmp(argv[3], "syscall_timing")) fp.Type = HV_FINGERPRINT_TYPE_SYSCALL_TIMING;
                else if (!strcmp(argv[3], "cache_pattern")) fp.Type = HV_FINGERPRINT_TYPE_CACHE_PATTERN;
                else if (!strcmp(argv[3], "cpuid_enum")) fp.Type = HV_FINGERPRINT_TYPE_CPUID_ENUM;
                else if (!strcmp(argv[3], "msr_enum")) fp.Type = HV_FINGERPRINT_TYPE_MSR_ENUM;
                else if (!strcmp(argv[3], "ept_violation")) fp.Type = HV_FINGERPRINT_TYPE_EPT_VIOLATION;
                else if (!strcmp(argv[3], "dma_activity")) fp.Type = HV_FINGERPRINT_TYPE_DMA_ACTIVITY;
                else if (!strcmp(argv[3], "timer_anomaly")) fp.Type = HV_FINGERPRINT_TYPE_TIMER_ANOMALY;
                else if (!strcmp(argv[3], "interrupt_storm")) fp.Type = HV_FINGERPRINT_TYPE_INTERRUPT_STORM;
                else { printf("tipo invalido\n"); rc = 1; }
                if (!rc) {
                    strcpy_s(fp.Name, sizeof(fp.Name), argv[3]);
                    fp.PatternSize = 1;
                    fp.Pattern[0] = argc >= 5 ? atoi(argv[4]) : 100;
                    fp.MinConfidence = 30;
                    fp.MinOccurrences = 3;
                    fp.WindowMs = 1000;
                    fp.RecommendedActions = HV_FP_ACTION_WARMING;
                    fp.Severity = 5;
                    if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_ADD_FINGERPRINT, &fp, sizeof(fp), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] fingerprint add gle=%lu\n", GetLastError()); rc = 2;
                    } else { printf("[OK] fingerprint added: %s\n", fp.Name); }
                }
            }
        } else if (!strcmp(argv[2], "match")) {
            HV_FINGERPRINT_MATCH match = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH, nullptr, 0, &match, sizeof(match), &ret, nullptr)) {
                printf("[ERRO] fingerprint match gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Fingerprint Match:\n  FingerprintIndex=%u Confidence=%u Timestamp=%llu\n",
                       match.FingerprintIndex, match.Confidence, match.Timestamp);
            }
        } else if (!strcmp(argv[2], "state")) {
            HV_FINGERPRINT_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] fingerprint state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Fingerprint State:\n  PatternCount=%u MatchCount=%u MatchesHead=%u MatchedCount=%u ThreatConf=%u\n",
                       state.PatternCount, state.MatchCount, state.MatchesHead, state.MatchedCount, state.LastThreatConfidence);
            }
        } else { printf("subcomando fingerprint invalido: %s\n", argv[2]); rc = 1; }
    }
    // Stage
    else if (!strcmp(sub, "stage")) {
        if (argc < 3) { printf("uso: hvctl tactical stage config|force|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "config")) {
            HV_STAGE_TRANSITION_CONFIG cfg = {0};
            cfg.Magic = HV_TACTICAL_MAGIC;
            cfg.Version = HV_TACTICAL_VERSION;
            cfg.WarmingThreshold = 20;
            cfg.ArmedThreshold = 40;
            cfg.ActiveThreshold = 60;
            cfg.LockdownThreshold = 80;
            cfg.RecoveryThreshold = 90;
            cfg.HysteresisPercent = 10;
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_SET_STAGE_CONFIG, &cfg, sizeof(cfg), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] stage config gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] stage config applied\n"); }
        } else if (!strcmp(argv[2], "force")) {
            if (argc < 4) { printf("uso: hvctl tactical stage force <DORMANT|WARMING|ARMED|ACTIVE|LOCKDOWN|RECOVERY>\n"); rc = 1; }
            else {
                uint32_t target = 0;
                if (!strcmp(argv[3], "DORMANT")) target = HV_STAGE_DORMANT;
                else if (!strcmp(argv[3], "WARMING")) target = HV_STAGE_WARMING;
                else if (!strcmp(argv[3], "ARMED")) target = HV_STAGE_ARMED;
                else if (!strcmp(argv[3], "ACTIVE")) target = HV_STAGE_ACTIVE;
                else if (!strcmp(argv[3], "LOCKDOWN")) target = HV_STAGE_LOCKDOWN;
                else if (!strcmp(argv[3], "RECOVERY")) target = HV_STAGE_RECOVERY;
                else { printf("stage invalido\n"); rc = 1; }
                if (!rc) {
                    HV_STAGE_TRANSITION t = {0};
                    t.Magic = HV_TACTICAL_MAGIC; t.Version = HV_TACTICAL_VERSION;
                    t.TargetStage = target; t.Force = TRUE;
                    if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_STAGE_TRANSITION, &t, sizeof(t), nullptr, 0, &ret, nullptr)) {
                        printf("[ERRO] stage force gle=%lu\n", GetLastError()); rc = 2;
                    } else { printf("[OK] stage forced to %s\n", argv[3]); }
                }
            }
        } else if (!strcmp(argv[2], "state")) {
            HV_STAGE_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_STAGE_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] stage state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                const char* stages[] = {"DORMANT","WARMING","ARMED","ACTIVE","LOCKDOWN","RECOVERY"};
                printf("Stage State:\n  Magic=0x%08X Version=%u Current=%s Previous=%s Auto=%u\n",
                       state.Magic, state.Version, stages[state.CurrentStage], stages[state.PreviousStage], state.AutoTransitionEnabled);
                printf("  StageEnterTime=%llu\n", state.StageEnterTime);
                for (int i = 0; i < 6; i++) {
                    printf("  %s: TimeInStage=%llu Trigger=%u\n", stages[i], state.TimeInStageMs[i], state.TransitionTrigger[i]);
                }
            }
        } else { printf("subcomando stage invalido: %s\n", argv[2]); rc = 1; }
    }
    // Decoy
    else if (!strcmp(sub, "decoy")) {
        if (argc < 3) { printf("uso: hvctl tactical decoy deploy|state\n"); rc = 1; }
        else if (!strcmp(argv[2], "deploy")) {
            HV_DECOY_CONFIG cfg = {0};
            cfg.Magic = HV_TACTICAL_MAGIC;
            cfg.Version = HV_TACTICAL_VERSION;
            cfg.ChannelMask = HV_DECOY_CHANNEL_MEMORY | HV_DECOY_CHANNEL_TIMING;
            cfg.Intensity = argc >= 4 ? atoi(argv[3]) : 50;
            cfg.DurationMs = 5000;
            cfg.GeographicSpread = 2;
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_DEPLOY_DECOYS, &cfg, sizeof(cfg), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] decoy deploy gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] decoys deployed\n"); }
        } else if (!strcmp(argv[2], "state")) {
            HV_DECOY_STATE state = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_DECOY_STATE, nullptr, 0, &state, sizeof(state), &ret, nullptr)) {
                printf("[ERRO] decoy state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("Decoy State:\n  ActiveCount=%u TotalDeployed=%llu\n", state.ActiveCount, state.TotalDeployed);
            }
        } else { printf("subcomando decoy invalido: %s\n", argv[2]); rc = 1; }
    }
    // FastPath
    else if (!strcmp(sub, "fastpath")) {
        if (argc < 3) { printf("uso: hvctl tactical fastpath stats|cmd <emergency|tactical|operational|diagnostic>\n"); rc = 1; }
        else if (!strcmp(argv[2], "stats")) {
            HV_FASTPATH_STATS stats = {0};
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_FASTPATH_STATS, nullptr, 0, &stats, sizeof(stats), &ret, nullptr)) {
                printf("[ERRO] fastpath stats gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("FastPath Stats:\n");
                printf("  Total=%llu Emerg=%llu Tact=%llu Ops=%llu Diag=%llu Drop=%llu\n",
                       stats.TotalCommands, stats.EmergencyCommands, stats.TacticalCommands,
                       stats.OperationalCommands, stats.DiagnosticCommands, stats.DroppedCommands);
                printf("  QueueDepth=%u QueuePeak=%u AvgLat[0]=%llu MaxLat[0]=%llu\n",
                       stats.QueueDepth, stats.QueuePeak, stats.AvgLatencyUs[0], stats.MaxLatencyUs[0]);
            }
        } else if (!strcmp(argv[2], "cmd") && argc >= 4) {
            uint32_t cmd_type = !strcmp(argv[3], "emergency") ? TACTICAL_CMD_EMERGENCY :
                                !strcmp(argv[3], "tactical") ? TACTICAL_CMD_TACTICAL :
                                !strcmp(argv[3], "operational") ? TACTICAL_CMD_OPERATIONAL :
                                !strcmp(argv[3], "diagnostic") ? TACTICAL_CMD_DIAGNOSTIC : 0xFF;
            if (cmd_type != 0xFF) {
                HV_FASTPATH_CMD cmd = {0};
                cmd.Magic = HV_FASTPATH_CMD_MAGIC;
                cmd.Version = HV_TACTICAL_VERSION;
                cmd.Priority = cmd_type;
                cmd.Action = HV_FASTPATH_ACTION_NONE;
                if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_FASTPATH_CMD, &cmd, sizeof(cmd), nullptr, 0, &ret, nullptr)) {
                    printf("[ERRO] fastpath cmd gle=%lu\n", GetLastError()); rc = 2;
                } else { printf("[OK] fastpath cmd %s sent\n", argv[3]); }
            } else { printf("tipo invalido: emergency|tactical|operational|diagnostic\n"); rc = 1; }
        } else { printf("subcomando fastpath invalido: %s\n", argv[2]); rc = 1; }
    }
    // Priority
    else if (!strcmp(sub, "priority")) {
        if (argc < 3) { printf("uso: hvctl tactical priority set|map\n"); rc = 1; }
        else { printf("[TODO] priority\n"); }
    }
    // Anomaly Injection (Emergency Debug)
    else if (!strcmp(sub, "inject")) {
        if (argc < 4) { printf("uso: hvctl tactical inject <type> <value>\n  types: 0=EPT_VIOLATION, 1=MSR_ACCESS, 2=CPUID_ENUM, 3=MSR_ACCESS, 4=CPUID_ENUM, 5=FORCE_THREAT\n"); rc = 1; }
        else {
            struct {
                uint32_t type;
                uint64_t value;
            } inject = { (uint32_t)atoi(argv[2]), (uint64_t)strtoull(argv[3], NULL, 10) };
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_INJECT_ANOMALY, &inject, sizeof(inject), nullptr, 0, &ret, nullptr)) {
                printf("[ERRO] inject anomaly gle=%lu\n", GetLastError()); rc = 2;
            } else { printf("[OK] anomaly injected: type=%u value=%llu\n", inject.type, inject.value); }
        }
    }
    // State
    else if (!strcmp(sub, "state")) {
        printf("[DEBUG] Calling tactical state...\n");
        size_t stateSize = sizeof(HV_TACTICAL_STATE);
        printf("[DEBUG] State size = %zu\n", stateSize);
        PHV_TACTICAL_STATE pState = (PHV_TACTICAL_STATE)malloc(stateSize);
        if (!pState) { printf("[ERRO] malloc failed\n"); rc = 2; }
        else {
            memset(pState, 0, stateSize);
            printf("[DEBUG] malloc OK\n");
            if (!DeviceIoControl(h, IOCTL_HV_TACTICAL_GET_TACTICAL_STATE, nullptr, 0, pState, stateSize, &ret, nullptr)) {
                printf("[ERRO] tactical state gle=%lu\n", GetLastError()); rc = 2;
            } else {
                printf("[DEBUG] IOCTL succeeded, ret=%lu\n", ret);
                HV_TACTICAL_STATE state = *pState;
                const char* stages[] = {"DORMANT","WARMING","ARMED","ACTIVE","LOCKDOWN","RECOVERY"};
                printf("=== TACTICAL STATE ===\n");
            printf("Scanner: Active=%u IntervalMs=%u Scans=%llu History=%u/%u Mask=0x%llX\n",
                   state.Scanner.Active, state.Scanner.IntervalMs, state.Scanner.TotalScans,
                   state.Scanner.HistoryCount, state.Scanner.HistoryHead, state.Scanner.MetricsMask);
            printf("Fingerprints: Patterns=%u Matches=%u Head=%u Matched=%u ThreatConf=%u\n",
                   state.Fingerprints.PatternCount, state.Fingerprints.MatchCount,
                   state.Fingerprints.MatchesHead, state.Fingerprints.MatchedCount,
                   state.Fingerprints.LastThreatConfidence);
            printf("Stage: %s (prev %s) Auto=%u EnterTime=%llu\n",
                   stages[state.Stage.CurrentStage], stages[state.Stage.PreviousStage],
                   state.Stage.AutoTransitionEnabled, state.Stage.StageEnterTime);
            printf("Decoys: Active=%u Total=%llu\n", state.Decoys.ActiveCount, state.Decoys.TotalDeployed);
            printf("FastPath: Total=%llu Q=%u/%u Emerg=%llu Tact=%llu Ops=%llu Diag=%llu Drop=%llu AvgLat[0]=%llu MaxLat[0]=%llu\n",
                   state.FastPath.TotalCommands, state.FastPath.QueueDepth, state.FastPath.QueuePeak,
                   state.FastPath.EmergencyCommands, state.FastPath.TacticalCommands,
                   state.FastPath.OperationalCommands, state.FastPath.DiagnosticCommands,
                   state.FastPath.DroppedCommands, state.FastPath.AvgLatencyUs[0], state.FastPath.MaxLatencyUs[0]);
            }
        }
    }
    else {
        printf("subcomando tatico invalido: %s\n", sub); rc = 1;
    }

    CloseHandle(h); return rc;
}




int main(int argc, char** argv) {
    if (argc < 2) { 
        printf("uso: hvctl tactical scanner|fingerprint|stage|decoy|fastpath|priority|state\n"); 
        return 1; 
    }
    if (!strcmp(argv[1], "tactical")) {
        return TacticalCmd(argc - 1, argv + 1);
    }
    printf("Comando nao reconhecido: %s\n", argv[1]);
    return 1;
}
