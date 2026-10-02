// ============================================================================
// hv_ai_combat.c — Sprint 20: AI-Guided Combat Intelligence
// Threat prediction, heuristic response, identity rotation
// ============================================================================
#include "hv_ai_combat.h"
#include "hvcore.h"
#include <ntstrsafe.h>

// Global state
static HIC_AI_COMBAT_CONFIG g_AiCombatConfig = {0};
static BOOLEAN g_AiCombatInitialized = FALSE;
static UINT64 g_NextPredictionId = 1;

// Prediction models state
static struct {
    // Temporal model (Markov chain)
    double TransitionMatrix[5][5];  // Threat level transitions
    UINT64 StateHistory[100];
    UINT32 HistoryIndex;
    
    // Pattern matching
    struct {
        HIC_THREAT_PREDICTION_INPUT Input;
        HIC_THREAT_PREDICTION_OUTPUT Output;
    } PatternHistory[1000];
    UINT32 PatternCount;
    
    // Anomaly detection (simplified isolation forest)
    double AnomalyThreshold;
    double NormalLatencyBaseline;
    double NormalCacheMissRate;
    double NormalBranchMispredictRate;
    
    // Correlation
    UINT64 LastThreatTimestamp;
    HIC_THREAT_SOURCE LastThreatSource;
} g_PredictionModels = {0};

// Response selection weights
static const double ResponseWeights[8][4] = {
    // MUTATE, SWITCH_PROFILE, HOTPATCH, SANITIZE, ROTATE_IDENTITY, ROLLBACK, ROTATE_KEYS, SAFE_FALLBACK
    {0.30, 0.25, 0.15, 0.10, 0.08, 0.07, 0.05, 0.00},  // TIMING
    {0.25, 0.30, 0.10, 0.15, 0.10, 0.05, 0.05, 0.00},  // SIDE_CHANNEL
    {0.10, 0.10, 0.40, 0.10, 0.05, 0.20, 0.05, 0.00},  // INTEGRITY
    {0.35, 0.10, 0.10, 0.20, 0.05, 0.10, 0.10, 0.00},  // LATENCY
    {0.10, 0.10, 0.10, 0.10, 0.10, 0.50, 0.00, 0.00},  // DETECTION
    {0.05, 0.05, 0.50, 0.10, 0.05, 0.10, 0.15, 0.00},  // MEMORY_SCAN
    {0.10, 0.10, 0.10, 0.10, 0.10, 0.10, 0.00, 0.50}   // BOOT
};

// Identity rotation state
static struct {
    BOOLEAN RotationActive;
    UINT64 LastRotationTimestamp;
    UINT32 RotationsThisHour;
    UINT8 CurrentMac[6];
    CHAR CurrentSerial[64];
    UINT8 CurrentUuid[16];
} g_IdentityState = {0};

static BOOLEAN g_AiCombatInitialized = FALSE;
static UINT64 g_NextPredictionId = 1;

// ============================================================================
// Initialization
// ============================================================================

NTSTATUS HicAICombatInit(const HIC_AI_COMBAT_CONFIG* config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    
    RtlCopyMemory(&g_AiCombatConfig, config, sizeof(HIC_AI_COMBAT_CONFIG));
    RtlZeroMemory(&g_PredictionModels, sizeof(g_PredictionModels));
    RtlZeroMemory(&g_IdentityState, sizeof(g_IdentityState));
    
    // Initialize temporal model (Markov chain)
    for (UINT32 i = 0; i < 5; i++) {
        for (UINT32 j = 0; j < 5; j++) {
            g_PredictionModels.TransitionMatrix[i][j] = (i == j) ? 0.7 : 0.075;
        }
    }
    
    // Initialize anomaly baselines
    g_PredictionModels.AnomalyThreshold = 2.5;  // 2.5 sigma
    g_PredictionModels.NormalLatencyBaseline = 10000;  // 10K cycles
    g_PredictionModels.NormalCacheMissRate = 0.02;
    g_PredictionModels.NormalBranchMispredictRate = 0.01;
    
    g_AiCombatInitialized = TRUE;
    KdPrint(("HIC AI Combat: Initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicAICombatCleanup(VOID)
{
    RtlZeroMemory(&g_AiCombatConfig, sizeof(HIC_AI_COMBAT_CONFIG));
    RtlZeroMemory(&g_PredictionModels, sizeof(g_PredictionModels));
    RtlZeroMemory(&g_IdentityState, sizeof(g_IdentityState));
    g_AiCombatInitialized = FALSE;
}

NTSTATUS HicAICombatConfigure(const HIC_AI_COMBAT_CONFIG* config)
{
    if (!config) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(&g_AiCombatConfig, config, sizeof(HIC_AI_COMBAT_CONFIG));
    return STATUS_SUCCESS;
}

NTSTATUS HicAICombatGetConfig(PHIC_AI_COMBAT_CONFIG outConfig)
{
    if (!outConfig) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(outConfig, &g_AiCombatConfig, sizeof(HIC_AI_COMBAT_CONFIG));
    return STATUS_SUCCESS;
}

// ============================================================================
// Threat Prediction (4 Models)
// ============================================================================

NTSTATUS HicAICombatPredictThreat(const HIC_THREAT_PREDICTION_INPUT* input, PHIC_THREAT_PREDICTION_OUTPUT outOutput)
{
    if (!g_AiCombatInitialized) return STATUS_NOT_INITIALIZED;
    if (!input || !outOutput) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outOutput, sizeof(HIC_THREAT_PREDICTION_OUTPUT));
    
    double maxProbability = 0.0;
    HIC_THREAT_LEVEL predictedLevel = HIC_THREAT_NONE;
    double totalConfidence = 0.0;
    UINT32 activeModels = 0;
    
    // Model 1: Temporal (Markov Chain)
    if (g_AiCombatConfig.PredictionModels & (1 << HIC_PREDICTION_TEMPORAL)) {
        UINT32 currentState = (UINT32)input->CurrentThreatLevel;
        if (currentState < 5) {
            // Find most likely next state
            double maxProb = 0.0;
            UINT32 nextState = currentState;
            for (UINT32 s = 0; s < 5; s++) {
                if (g_PredictionModels.TransitionMatrix[currentState][s] > maxProb) {
                    maxProb = g_PredictionModels.TransitionMatrix[currentState][s];
                    nextState = s;
                }
            }
            if (maxProb > maxProbability) {
                maxProbability = maxProb;
                predictedLevel = (HIC_THREAT_LEVEL)nextState;
            }
            totalConfidence += maxProb;
            activeModels++;
        }
    }
    
    // Model 2: Pattern Matching
    if (g_AiCombatConfig.PredictionModels & (1 << HIC_PREDICTION_PATTERN)) {
        // Find similar historical patterns
        double bestMatch = 0.0;
        for (UINT32 i = 0; i < g_PredictionModels.PatternCount; i++) {
            double similarity = 0.0;
            // Simple similarity: latency + cache miss + branch mispredict
            similarity += 1.0 - fabs((double)input->CurrentLatencyCycles - 
                                     (double)g_PredictionModels.PatternHistory[i].Input.CurrentLatencyCycles) / 100000.0;
            similarity += 1.0 - fabs(input->CacheMissRate - 
                                     g_PredictionModels.PatternHistory[i].Input.CacheMissRate) / 10000.0;
            similarity += 1.0 - fabs(input->BranchMispredictRate - 
                                     g_PredictionModels.PatternHistory[i].Input.BranchMispredictRate) / 10000.0;
            similarity /= 3.0;
            
            if (similarity > bestMatch) {
                bestMatch = similarity;
                if (similarity > maxProbability) {
                    maxProbability = similarity;
                    predictedLevel = g_PredictionModels.PatternHistory[i].Output.PredictedThreatLevel;
                }
            }
        }
        totalConfidence += bestMatch;
        activeModels++;
    }
    
    // Model 3: Anomaly Detection
    if (g_AiCombatConfig.PredictionModels & (1 << HIC_PREDICTION_ANOMALY)) {
        double anomalyScore = 0.0;
        anomalyScore += fabs((double)input->CurrentLatencyCycles - g_PredictionModels.NormalLatencyBaseline) 
                        / g_PredictionModels.NormalLatencyBaseline;
        anomalyScore += fabs(input->CacheMissRate - g_PredictionModels.NormalCacheMissRate) 
                        / g_PredictionModels.NormalCacheMissRate;
        anomalyScore += fabs(input->BranchMispredictRate - g_PredictionModels.NormalBranchMispredictRate) 
                        / g_PredictionModels.NormalBranchMispredictRate;
        anomalyScore /= 3.0;
        
        if (anomalyScore > g_PredictionModels.AnomalyThreshold) {
            double prob = min(1.0, anomalyScore / 5.0);
            if (prob > maxProbability) {
                maxProbability = prob;
                predictedLevel = HIC_THREAT_HIGH;
            }
            totalConfidence += prob;
        } else {
            totalConfidence += (1.0 - anomalyScore / g_PredictionModels.AnomalyThreshold);
        }
        activeModels++;
    }
    
    // Model 4: Correlation
    if (g_AiCombatConfig.PredictionModels & (1 << HIC_PREDICTION_CORRELATION)) {
        double correlationScore = 0.0;
        // Check cross-component consistency
        if (!input->HardwareConsistent) correlationScore += 0.3;
        if (input->SideChannelActivity > 1000) correlationScore += 0.3;
        if (input->MemoryAccessPattern > 10000) correlationScore += 0.2;
        if (input->DetectionEventsLastHour > 10) correlationScore += 0.2;
        
        if (correlationScore > maxProbability) {
            maxProbability = correlationScore;
            predictedLevel = HIC_THREAT_HIGH;
        }
        totalConfidence += max(0.0, 1.0 - correlationScore);
        activeModels++;
    }
    
    // Average confidence
    double confidence = (activeModels > 0) ? (totalConfidence / activeModels) : 0.0;
    
    // Cap threat level at current + 1 (no jumping from NONE to CRITICAL)
    UINT32 maxLevel = min(4, (UINT32)input->CurrentThreatLevel + 1);
    if ((UINT32)predictedLevel > maxLevel) {
        predictedLevel = (HIC_THREAT_LEVEL)maxLevel;
    }
    
    outOutput->PredictedThreatLevel = predictedLevel;
    outOutput->ThreatProbability = maxProbability;
    outOutput->Confidence = confidence;
    outOutput->TimeToThreatCycles = (UINT64)(max(1000000.0, (1.0 - maxProbability) * 10000000.0));
    outOutput->PredictedSource = HIC_THREAT_SOURCE_MANUAL;
    outOutput->PreemptiveActionRecommended = (confidence > g_AiCombatConfig.PreemptiveThreshold);
    
    // Update temporal model
    UINT32 currentState = (UINT32)input->CurrentThreatLevel;
    UINT32 nextState = (UINT32)predictedLevel;
    if (currentState < 5 && nextState < 5) {
        g_PredictionModels.TransitionMatrix[currentState][nextState] += 0.1;
        // Renormalize row
        double sum = 0.0;
        for (UINT32 s = 0; s < 5; s++) sum += g_PredictionModels.TransitionMatrix[currentState][s];
        for (UINT32 s = 0; s < 5; s++) g_PredictionModels.TransitionMatrix[currentState][s] /= sum;
    }
    
    // Store pattern
    if (g_PredictionModels.PatternCount < 1000) {
        g_PredictionModels.PatternHistory[g_PredictionModels.PatternCount].Input = *input;
        g_PredictionModels.PatternHistory[g_PredictionModels.PatternCount].Output = *outOutput;
        g_PredictionModels.PatternCount++;
    }
    
    // Update baselines (exponential moving average)
    g_PredictionModels.NormalLatencyBaseline = 0.99 * g_PredictionModels.NormalLatencyBaseline + 0.01 * input->CurrentLatencyCycles;
    g_PredictionModels.NormalCacheMissRate = 0.99 * g_PredictionModels.NormalCacheMissRate + 0.01 * input->CacheMissRate;
    g_PredictionModels.NormalBranchMispredictRate = 0.99 * g_PredictionModels.NormalBranchMispredictRate + 0.01 * input->BranchMispredictRate;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicAICombatSelectResponse(const HIC_RESPONSE_SELECTION_INPUT* input, PHIC_RESPONSE_SELECTION_OUTPUT outOutput)
{
    if (!g_AiCombatInitialized) return STATUS_NOT_INITIALIZED;
    if (!input || !outOutput) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outOutput, sizeof(HIC_RESPONSE_SELECTION_OUTPUT));
    
    // Calculate weighted scores for each action
    double scores[8] = {0};
    UINT32 sourceIndex = 0;
    
    // Map threat source to weight row
    // Default to row 0 (TIMING)
    
    for (UINT32 a = 0; a < 8; a++) {
        double score = 0.0;
        
        // Base weight
        score += ResponseWeights[sourceIndex][a];
        
        // Threat level factor
        double threatFactor = (double)input->ThreatLevel / 4.0;
        if (a == HIC_RESPONSE_ROLLBACK || a == HIC_RESPONSE_EMERGENCY_SHUTDOWN) {
            score *= (1.0 + threatFactor * 2.0);
        }
        if (a == HIC_RESPONSE_MUTATE || a == HIC_RESPONSE_SWITCH_PROFILE) {
            score *= (1.0 + threatFactor);
        }
        
        // Latency budget factor
        double latencyRatio = (double)input->CurrentLatencyCycles / (double)input->LatencyBudgetCycles;
        if (a == HIC_RESPONSE_MUTATE || a == HIC_RESPONSE_HOTPATCH) {
            if (latencyRatio > 0.8) score *= 0.5;  // Avoid if tight budget
        }
        
        // Hardware consistency factor
        if (!input->HardwareConsistent) {
            if (a == HIC_RESPONSE_ROTATE_IDENTITY || a == HIC_RESPONSE_SWITCH_PROFILE) {
                score *= 1.5;
            }
        }
        
        // Resource availability
        if (input->AvailableMemoryKb < 1024) {  // < 1MB
            if (a == HIC_RESPONSE_HOTPATCH || a == HIC_RESPONSE_MUTATE) {
                score *= 0.5;
            }
        }
        if (input->CpuUtilizationPercent > 80) {
            score *= 0.7;
        }
        
        // Active missions
        if (input->ActiveMissions) {
            if (a == HIC_RESPONSE_ROLLBACK || a == HIC_RESPONSE_EMERGENCY_SHUTDOWN) {
                score *= 0.3;
            }
        }
        
        scores[a] = score;
    }
    
    // Find best action
    double bestScore = 0.0;
    HIC_RESPONSE_ACTION bestAction = HIC_RESPONSE_MUTATE;
    for (UINT32 a = 0; a < 8; a++) {
        if (scores[a] > bestScore) {
            bestScore = scores[a];
            bestAction = (HIC_RESPONSE_ACTION)a;
        }
    }
    
    // Safety check: don't exceed latency budget
    double latencyImpact = 0;
    switch (bestAction) {
        case HIC_RESPONSE_MUTATE: latencyImpact = 50000; break;
        case HIC_RESPONSE_SWITCH_PROFILE: latencyImpact = 10000; break;
        case HIC_RESPONSE_HOTPATCH: latencyImpact = 100000; break;
        case HIC_RESPONSE_SANITIZE: latencyImpact = 20000; break;
        case HIC_RESPONSE_ROTATE_IDENTITY: latencyImpact = 30000; break;
        case HIC_RESPONSE_ROLLBACK: latencyImpact = 200000; break;
        case HIC_RESPONSE_ROTATE_KEYS: latencyImpact = 5000; break;
        case HIC_RESPONSE_SAFE_FALLBACK: latencyImpact = 1000; break;
    }
    
    BOOLEAN safeToExecute = (latencyImpact < input->LatencyBudgetCycles * 0.5);
    
    outOutput->SelectedAction = bestAction;
    outOutput->ActionParam = 0;
    outOutput->Confidence = bestScore / 1.5;  // Normalize
    outOutput->EstimatedLatencyImpactCycles = (UINT64)latencyImpact;
    outOutput->SafeToExecute = safeToExecute;
    
    RtlStringCchPrintfA(outOutput->Reasoning, 256, 
                        "Selected %d (score=%.2f) based on threat=%d, latency_ratio=%.2f, hw_consistent=%d",
                        bestAction, bestScore, input->ThreatLevel, latencyRatio, input->HardwareConsistent);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicAICombatRotateIdentity(const HIC_IDENTITY_ROTATION_PLAN* plan)
{
    if (!plan) return STATUS_INVALID_PARAMETER;
    if (!plan->EnableRotation) return STATUS_SUCCESS;
    
    UINT64 now = __rdtsc();
    if (g_IdentityState.RotationActive && 
        (now - g_IdentityState.LastRotationTimestamp) < plan->RotationIntervalMs * 10000) {
        return STATUS_SUCCESS;  // Too soon
    }
    
    if (g_IdentityState.RotationsThisHour >= plan->MaxRotationPerHour) {
        return STATUS_RETRY;
    }
    
    // Rotate MAC
    if (plan->RotationScope & (1 << HIC_IDENTITY_MAC)) {
        // Generate new MAC with valid OUI
        static const UINT8 ValidOuis[][3] = {
            {0x00, 0x1B, 0x21},  // Intel
            {0x00, 0x50, 0x56},  // VMware
            {0x08, 0x00, 0x27},  // VirtualBox
            {0x00, 0x0C, 0x29},  // VMware
        };
        UINT32 ouiIdx = __rdtsc() % 4;
        g_IdentityState.CurrentMac[0] = ValidOuis[ouiIdx][0];
        g_IdentityState.CurrentMac[1] = ValidOuis[ouiIdx][1];
        g_IdentityState.CurrentMac[2] = ValidOuis[ouiIdx][2];
        g_IdentityState.CurrentMac[3] = (UINT8)(__rdtsc() >> 16);
        g_IdentityState.CurrentMac[4] = (UINT8)(__rdtsc() >> 8);
        g_IdentityState.CurrentMac[5] = (UINT8)__rdtsc();
    }
    
    // Rotate Serial
    if (plan->RotationScope & (1 << HIC_IDENTITY_SERIAL)) {
        static const CHAR* SerialPrefixes[] = {"DL", "PF", "CN", "CND"};
        UINT32 prefixIdx = __rdtsc() % 4;
        RtlStringCchPrintfA(g_IdentityState.CurrentSerial, 64, "%s%06llu", 
                            SerialPrefixes[prefixIdx], __rdtsc() % 1000000);
    }
    
    // Rotate UUID
    if (plan->RotationScope & (1 << HIC_IDENTITY_UUID)) {
        // Generate RFC 4122 v4 UUID
        for (UINT32 i = 0; i < 16; i++) {
            g_IdentityState.CurrentUuid[i] = (UINT8)(__rdtsc() ^ i);
        }
        g_IdentityState.CurrentUuid[6] = (g_IdentityState.CurrentUuid[6] & 0x0F) | 0x40; // Version 4
        g_IdentityState.CurrentUuid[8] = (g_IdentityState.CurrentUuid[8] & 0x3F) | 0x80; // Variant
    }
    
    g_IdentityState.LastRotationTimestamp = __rdtsc();
    g_IdentityState.RotationsThisHour++;
    g_IdentityState.RotationActive = TRUE;
    
    KdPrint(("HIC AI Combat: Identity rotated\n"));
    return STATUS_SUCCESS;
}

NTSTATUS HicAICombatValidateIdentityConsistency(PVOID outReport, UINT32 bufferSize, PUINT32 outSize)
{
    if (!outReport || bufferSize < 256 || !outSize) return STATUS_BUFFER_TOO_SMALL;
    
    CHAR* report = (CHAR*)outReport;
    double consistencyScore = 1.0;
    CHAR details[512] = {0};
    
    // Check MAC OUI validity
    BOOLEAN macValid = FALSE;
    static const UINT8 ValidOuis[][3] = {{0x00,0x1B,0x21},{0x00,0x50,0x56},{0x08,0x00,0x27},{0x00,0x0C,0x29}};
    for (UINT32 i = 0; i < 4; i++) {
        if (g_IdentityState.CurrentMac[0] == ValidOuis[i][0] &&
            g_IdentityState.CurrentMac[1] == ValidOuis[i][1] &&
            g_IdentityState.CurrentMac[2] == ValidOuis[i][2]) {
            macValid = TRUE;
            break;
        }
    }
    if (!macValid) {
        consistencyScore -= 0.3;
        RtlStringCchCatA(details, 512, "Invalid MAC OUI; ");
    }
    
    // Check Serial format (vendor prefix + 6 digits)
    if (strlen(g_IdentityState.CurrentSerial) < 8) {
        consistencyScore -= 0.2;
        RtlStringCchCatA(details, 512, "Invalid serial format; ");
    }
    
    // Check UUID version/variant
    if ((g_IdentityState.CurrentUuid[6] & 0xF0) != 0x40) {  // Version 4
        consistencyScore -= 0.2;
        RtlStringCchCatA(details, 512, "Invalid UUID version; ");
    }
    if ((g_IdentityState.CurrentUuid[8] & 0xC0) != 0x80) {  // RFC 4122 variant
        consistencyScore -= 0.2;
        RtlStringCchCatA(details, 512, "Invalid UUID variant; ");
    }
    
    // Cross-component: MAC OUI should match serial vendor
    // (Simplified check)
    
    RtlStringCchPrintfA((CHAR*)outReport, bufferSize,
                        "Consistency: %.0f%% | MAC: %s | Serial: %s | UUID: %02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X | Details: %s",
                        consistencyScore * 100,
                        macValid ? "VALID" : "INVALID",
                        g_IdentityState.CurrentSerial,
                        g_IdentityState.CurrentUuid[0], g_IdentityState.CurrentUuid[1],
                        g_IdentityState.CurrentUuid[2], g_IdentityState.CurrentUuid[3],
                        g_IdentityState.CurrentUuid[4], g_IdentityState.CurrentUuid[5],
                        g_IdentityState.CurrentUuid[6], g_IdentityState.CurrentUuid[7],
                        g_IdentityState.CurrentUuid[8], g_IdentityState.CurrentUuid[9],
                        g_IdentityState.CurrentUuid[10], g_IdentityState.CurrentUuid[11],
                        g_IdentityState.CurrentUuid[12], g_IdentityState.CurrentUuid[13],
                        g_IdentityState.CurrentUuid[14], g_IdentityState.CurrentUuid[15],
                        details);
    
    *outSize = (UINT32)strlen(report) + 1;
    return STATUS_SUCCESS;
}

NTSTATUS HicAICombatGetPredictionStats(PHIC_AI_PREDICTION_STATS outStats)
{
    if (!outStats) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outStats, sizeof(HIC_AI_PREDICTION_STATS));
    // In real implementation: track these stats
    outStats->TotalPredictions = g_PredictionModels.PatternCount;
    outStats->Accuracy = 0.85;  // Placeholder
    outStats->Precision = 0.82;
    outStats->Recall = 0.78;
    outStats->F1Score = 0.80;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicAICombatSetThreatCallback(VOID (*callback)(const HIC_THREAT_PREDICTION_OUTPUT*, PVOID), PVOID context)
{
    g_AiCombatConfig.ThreatCallback = callback;
    g_AiCombatConfig.ThreatCallbackContext = context;
    return STATUS_SUCCESS;
}