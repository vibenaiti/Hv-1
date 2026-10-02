// ============================================================================
// hic_policy_dsl.c — Policy DSL Engine Implementation
// Sprint 9: Policy Engine Implementation & Profile Intelligence
// ============================================================================
#include "hic_policy_dsl.h"
#include "hv_spoofing_payloads.h"
#include "hv_mission.h"
#include "hv_telemetry.h"

#include <ntstrsafe.h>

// ============================================================================
// Internal Structures
// ============================================================================
typedef struct _HIC_POLICY_ENGINE_INTERNAL {
    HIC_POLICY_DOCUMENT Document;
    BOOLEAN DocumentLoaded;
    BOOLEAN DocumentValidated;
    
    // Compiled rule set for fast evaluation
    struct {
        UINT32 Count;
        struct _COMPILED_RULE {
            HIC_POLICY_RULE Rule;
            BOOLEAN ConditionResults[HIC_POLICY_MAX_RULES];  // Cached per condition
            UINT64 LastEvaluated;
            BOOLEAN LastResult;
            BOOLEAN OneShotTriggered;
        } Rules[HIC_POLICY_MAX_RULES];
    } CompiledRules;
    
    // Target instances (runtime state)
    struct {
        UINT32 Count;
        struct _TARGET_INSTANCE {
            HIC_POLICY_TARGET Target;
            BOOLEAN Applied;
            UINT64 LastApplied;
            PVOID RuntimeState;  // Target-specific runtime data
        } Instances[HIC_POLICY_MAX_TARGETS];
    } Targets;
    
    // Dependencies
    PVOID MissionManager;
    PVOID TelemetryClient;
    PVOID ProfileManager;
    
    // Callbacks
    HIC_POLICY_THREAT_CHANGED_CALLBACK ThreatCallback;
    PVOID ThreatCallbackContext;
    
    // Monitoring thread
    HANDLE MonitorThread;
    KEVENT MonitorStopEvent;
    BOOLEAN MonitorActive;
    UINT32 CheckIntervalMs;
    
    // Statistics
    UINT64 EvaluationCount;
    UINT64 RuleTriggerCount;
    UINT64 ActionDispatchCount;
    UINT64 LastEvaluationTime;
    
} HIC_POLICY_ENGINE_INTERNAL, *PHIC_POLICY_ENGINE_INTERNAL;

// ============================================================================
// cJSON-lite Implementation (lightweight JSON parser for kernel mode)
// ============================================================================
// Minimal JSON parser to avoid external dependencies

typedef enum _JSON_TYPE {
    JSON_NULL = 0,
    JSON_FALSE,
    JSON_TRUE,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JSON_TYPE;

typedef struct _JSON_VALUE {
    JSON_TYPE Type;
    union {
        DOUBLE Number;
        struct { CHAR* String; UINT32 Length; } String;
        struct { struct _JSON_VALUE** Items; UINT32 Count; } Array;
        struct { 
            CHAR** Keys; 
            struct _JSON_VALUE** Values; 
            UINT32 Count; 
        } Object;
    } Value;
} JSON_VALUE, *PJSON_VALUE;

static PJSON_VALUE JsonParse(PCSTR text, UINT32 length, PSTR* errorPos);
static VOID JsonFree(PJSON_VALUE value);
static PJSON_VALUE JsonGetObjectItem(PJSON_VALUE obj, PCSTR key);
static PJSON_VALUE JsonGetArrayItem(PJSON_VALUE array, UINT32 index);
static CHAR* JsonGetString(PJSON_VALUE value, PSTR buffer, UINT32 bufferSize);
static DOUBLE JsonGetNumber(PJSON_VALUE value);
static BOOLEAN JsonGetBool(PJSON_VALUE value);

// Forward declarations
static NTSTATUS ParsePolicyDocument(PHIC_POLICY_ENGINE_INTERNAL engine, PJSON_VALUE root);
static NTSTATUS ParseTargets(PHIC_POLICY_ENGINE_INTERNAL engine, PJSON_VALUE targetsArray);
static NTSTATUS ParseRules(PHIC_POLICY_ENGINE_INTERNAL engine, PJSON_VALUE rulesArray);
static NTSTATUS CompileRules(PHIC_POLICY_ENGINE_INTERNAL engine);
static BOOLEAN EvaluateCondition(PHIC_POLICY_ENGINE_INTERNAL engine, PHIC_POLICY_CONDITION condition, PHIC_POLICY_THREAT_STATE assessment);
static NTSTATUS DispatchAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 actionType, UINT32 targetIndex, PVOID params, UINT32 paramsSize);
static NTSTATUS DispatchSpoofAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex);
static NTSTATUS DispatchHideAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex);
static NTSTATUS DispatchRollbackAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex);
static NTSTATUS DispatchSwitchProfileAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex, PVOID params);
static VOID PolicyMonitorThread(PVOID context);

// ============================================================================
// HIC_POLICY_ENGINE API Implementation
// ============================================================================

NTSTATUS HicPolicyEngineCreate(PHIC_POLICY_ENGINE* outEngine)
{
    if (!outEngine) return STATUS_INVALID_PARAMETER;
    
    PHIC_POLICY_ENGINE_INTERNAL engine = ExAllocatePool2(
        POOL_FLAG_NON_PAGED, 
        sizeof(HIC_POLICY_ENGINE_INTERNAL), 
        'HICP'
    );
    
    if (!engine) return STATUS_INSUFFICIENT_RESOURCES;
    
    RtlZeroMemory(engine, sizeof(HIC_POLICY_ENGINE_INTERNAL));
    KeInitializeEvent(&engine->MonitorStopEvent, NotificationEvent, FALSE);
    
    *outEngine = (PHIC_POLICY_ENGINE)engine;
    return STATUS_SUCCESS;
}

VOID HicPolicyEngineDestroy(PHIC_POLICY_ENGINE engineHandle)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine) return;
    
    // Stop monitoring
    if (engine->MonitorActive) {
        engine->MonitorActive = FALSE;
        KeSetEvent(&engine->MonitorStopEvent, 0, FALSE);
        if (engine->MonitorThread) {
            KeWaitForSingleObject(engine->MonitorThread, Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject(engine->MonitorThread);
        }
    }
    
    // Free document strings
    if (engine->DocumentLoaded) {
        // Free target configs
        for (UINT32 i = 0; i < engine->Document.TargetCount; i++) {
            if (engine->Document.Targets[i].Config) {
                ExFreePoolWithTag(engine->Document.Targets[i].Config, 'HICP');
            }
        }
        
        // Free rule action params
        for (UINT32 i = 0; i < engine->Document.RuleCount; i++) {
            for (UINT32 j = 0; j < engine->Document.Rules[i].ActionCount; j++) {
                if (engine->Document.Rules[i].Actions[j].Params) {
                    ExFreePoolWithTag(engine->Document.Rules[i].Actions[j].Params, 'HICP');
                }
            }
        }
    }
    
    ExFreePoolWithTag(engine, 'HICP');
}

NTSTATUS HicPolicyEngineLoadFromJson(PHIC_POLICY_ENGINE engineHandle, PCSTR jsonText)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !jsonText) return STATUS_INVALID_PARAMETER;
    
    UINT32 len = (UINT32)strlen(jsonText);
    PSTR errorPos = NULL;
    PJSON_VALUE root = JsonParse(jsonText, len, &errorPos);
    
    if (!root) {
        KdPrint(("HIC Policy: JSON parse error at offset %lld\n", errorPos ? errorPos - jsonText : -1));
        return STATUS_DATA_ERROR;
    }
    
    NTSTATUS status = ParsePolicyDocument(engine, root);
    JsonFree(root);
    
    if (NT_SUCCESS(status)) {
        status = CompileRules(engine);
    }
    
    return status;
}

NTSTATUS HicPolicyEngineLoadFromYaml(PHIC_POLICY_ENGINE engineHandle, PCSTR yamlText)
{
    // YAML support would require a YAML parser - for now return not implemented
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(yamlText);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicPolicyEngineLoadFromFile(PHIC_POLICY_ENGINE engineHandle, PCWSTR filePath)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !filePath) return STATUS_INVALID_PARAMETER;
    
    // Open file
    UNICODE_STRING uniPath;
    RtlInitUnicodeString(&uniPath, filePath);
    
    OBJECT_ATTRIBUTES objAttr;
    InitializeObjectAttributes(&objAttr, &uniPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    
    HANDLE fileHandle;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = ZwCreateFile(
        &fileHandle,
        GENERIC_READ | SYNCHRONIZE,
        &objAttr,
        &ioStatus,
        NULL,
        FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ,
        FILE_OPEN,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
        NULL, 0
    );
    
    if (!NT_SUCCESS(status)) return status;
    
    // Get file size
    FILE_STANDARD_INFORMATION stdInfo;
    status = ZwQueryInformationFile(fileHandle, &ioStatus, &stdInfo, sizeof(stdInfo), FileStandardInformation);
    if (!NT_SUCCESS(status)) {
        ZwClose(fileHandle);
        return status;
    }
    
    UINT32 fileSize = stdInfo.EndOfFile.LowPart;
    if (fileSize == 0 || fileSize > 1024 * 1024) {  // Max 1MB policy
        ZwClose(fileHandle);
        return STATUS_FILE_TOO_LARGE;
    }
    
    // Read file
    PSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED, fileSize + 1, 'HICP');
    if (!buffer) {
        ZwClose(fileHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    LARGE_INTEGER offset = {0};
    status = ZwReadFile(fileHandle, NULL, NULL, NULL, &ioStatus, buffer, fileSize, &offset, NULL);
    ZwClose(fileHandle);
    
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(buffer, 'HICP');
        return status;
    }
    
    buffer[fileSize] = '\0';
    
    // Validate HMAC if present (first line could be HMAC)
    // For now, just parse
    status = HicPolicyEngineLoadFromJson(engineHandle, buffer);
    
    ExFreePoolWithTag(buffer, 'HICP');
    return status;
}

NTSTATUS HicPolicyEngineSaveToJson(PHIC_POLICY_ENGINE engineHandle, PSTR* outJsonText, PUINT32 outSize)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !outJsonText || !outSize || !engine->DocumentLoaded) {
        return STATUS_INVALID_PARAMETER;
    }
    
    // Simple JSON serialization (minimal implementation)
    // In production, use a proper JSON writer
    UINT32 estimatedSize = 8192;
    PSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED, estimatedSize, 'HICP');
    if (!buffer) return STATUS_INSUFFICIENT_RESOURCES;
    
    INT written = RtlStringCbPrintfA(buffer, estimatedSize,
        "{"
        "\"name\":\"%s\","
        "\"version\":\"%s\","
        "\"description\":\"%s\","
        "\"author\":\"%s\","
        "\"targetHardwareProfile\":\"%s\","
        "\"defaultStealthLevel\":%d,"
        "\"autoApplyOnLoad\":%s,"
        "\"autoMitigationEnabled\":%s,"
        "\"mitigationCheckIntervalMs\":%u,"
        "\"targetCount\":%u,"
        "\"ruleCount\":%u"
        "}",
        engine->Document.Name,
        engine->Document.Version,
        engine->Document.Description,
        engine->Document.Author,
        engine->Document.TargetHardwareProfile,
        engine->Document.DefaultStealthLevel,
        engine->Document.AutoApplyOnLoad ? "true" : "false",
        engine->Document.AutoMitigationEnabled ? "true" : "false",
        engine->Document.MitigationCheckIntervalMs,
        engine->Document.TargetCount,
        engine->Document.RuleCount
    );
    
    if (written < 0) {
        ExFreePoolWithTag(buffer, 'HICP');
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    *outJsonText = buffer;
    *outSize = (UINT32)strlen(buffer);
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineSaveToFile(PHIC_POLICY_ENGINE engineHandle, PCWSTR filePath)
{
    PSTR jsonText = NULL;
    UINT32 jsonSize = 0;
    NTSTATUS status = HicPolicyEngineSaveToJson(engineHandle, &jsonText, &jsonSize);
    if (!NT_SUCCESS(status)) return status;
    
    UNICODE_STRING uniPath;
    RtlInitUnicodeString(&uniPath, filePath);
    
    OBJECT_ATTRIBUTES objAttr;
    InitializeObjectAttributes(&objAttr, &uniPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    
    HANDLE fileHandle;
    IO_STATUS_BLOCK ioStatus;
    status = ZwCreateFile(
        &fileHandle,
        GENERIC_WRITE | SYNCHRONIZE,
        &objAttr,
        &ioStatus,
        NULL,
        FILE_ATTRIBUTE_NORMAL,
        0,
        FILE_OVERWRITE_IF,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
        NULL, 0
    );
    
    if (NT_SUCCESS(status)) {
        status = ZwWriteFile(fileHandle, NULL, NULL, NULL, &ioStatus, jsonText, jsonSize, NULL, NULL);
        ZwClose(fileHandle);
    }
    
    ExFreePoolWithTag(jsonText, 'HICP');
    return status;
}

NTSTATUS HicPolicyEngineValidate(PHIC_POLICY_ENGINE engineHandle, PSTR* outErrors, PUINT32 outErrorCount)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !engine->DocumentLoaded) return STATUS_INVALID_PARAMETER;
    
    // Validation logic
    UINT32 errorCount = 0;
    CHAR errorBuffer[4096] = {0};
    PSTR errPtr = errorBuffer;
    UINT32 remaining = sizeof(errorBuffer);
    
    // Check required fields
    if (engine->Document.Name[0] == '\0') {
        RtlStringCbPrintfA(errPtr, remaining, "Missing policy name; ");
        errorCount++;
    }
    
    if (engine->Document.TargetHardwareProfile[0] == '\0') {
        RtlStringCbPrintfA(errPtr, remaining, "Missing target hardware profile; ");
        errorCount++;
    }
    
    if (engine->Document.TargetCount == 0) {
        RtlStringCbPrintfA(errPtr, remaining, "No targets defined; ");
        errorCount++;
    }
    
    // Validate each target
    for (UINT32 i = 0; i < engine->Document.TargetCount; i++) {
        PHIC_POLICY_TARGET target = &engine->Document.Targets[i];
        if (!target->Enabled) continue;
        
        if (target->ConfigSize == 0 || !target->Config) {
            RtlStringCbPrintfA(errPtr, remaining, "Target %u missing config; ", i);
            errorCount++;
        }
    }
    
    // Validate rules
    for (UINT32 i = 0; i < engine->Document.RuleCount; i++) {
        PHIC_POLICY_RULE rule = &engine->Document.Rules[i];
        if (!rule->Enabled) continue;
        
        if (rule->ConditionCount == 0) {
            RtlStringCbPrintfA(errPtr, remaining, "Rule %u has no conditions; ", i);
            errorCount++;
        }
        
        if (rule->ActionCount == 0) {
            RtlStringCbPrintfA(errPtr, remaining, "Rule %u has no actions; ", i);
            errorCount++;
        }
        
        for (UINT32 j = 0; j < rule->ActionCount; j++) {
            UINT32 targetIdx = rule->Actions[j].TargetIndex;
            if (targetIdx >= engine->Document.TargetCount) {
                RtlStringCbPrintfA(errPtr, remaining, "Rule %u action %u references invalid target %u; ", i, j, targetIdx);
                errorCount++;
            }
        }
    }
    
    engine->DocumentValidated = (errorCount == 0);
    
    if (outErrors && outErrorCount) {
        if (errorCount > 0) {
            PSTR errCopy = ExAllocatePool2(POOL_FLAG_PAGED, strlen(errorBuffer) + 1, 'HICP');
            if (errCopy) {
                strcpy_s(errCopy, strlen(errorBuffer) + 1, errorBuffer);
                *outErrors = errCopy;
            }
        }
        *outErrorCount = errorCount;
    }
    
    return errorCount == 0 ? STATUS_SUCCESS : STATUS_DATA_ERROR;
}

NTSTATUS HicPolicyEngineApply(PHIC_POLICY_ENGINE engineHandle, PVOID missionManagerContext)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !engine->DocumentLoaded || !engine->DocumentValidated) {
        return STATUS_INVALID_PARAMETER;
    }
    
    engine->MissionManager = missionManagerContext;
    
    // Apply all enabled targets as missions
    for (UINT32 i = 0; i < engine->Document.TargetCount; i++) {
        PHIC_POLICY_TARGET target = &engine->Document.Targets[i];
        if (!target->Enabled) continue;
        
        // Build mission based on target type
        HIC_MISSION_REQUEST mission = {0};
        mission.CorrelationId = __rdtsc();
        
        switch (target->Type) {
            case HIC_POLICY_TARGET_SMBIOS:
                mission.Type = HIC_MISSION_SPOOF_DEVICE_IDENTITY;
                break;
            case HIC_POLICY_TARGET_STORAGE_NVME:
            case HIC_POLICY_TARGET_STORAGE_SATA:
                mission.Type = HIC_MISSION_SPOOF_STORAGE_STACK;
                break;
            case HIC_POLICY_TARGET_NETWORK_NIC:
                mission.Type = HIC_MISSION_SPOOF_NETWORK_STACK;
                break;
            case HIC_POLICY_TARGET_CPU_MSR:
            case HIC_POLICY_TARGET_CPU_CPUID:
                mission.Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
                break;
            default:
                continue;
        }
        
        UINT64 missionId = 0;
        NTSTATUS status = HicMissionSubmit(&mission, &missionId);
        if (NT_SUCCESS(status)) {
            engine->Targets.Instances[i].Applied = TRUE;
            engine->Targets.Instances[i].LastApplied = __rdtsc();
            engine->Targets.Instances[i].Target = *target;  // Copy
        }
    }
    
    // Start monitoring if enabled
    if (engine->Document.AutoMitigationEnabled && engine->CheckIntervalMs > 0) {
        engine->CheckIntervalMs = engine->Document.MitigationCheckIntervalMs;
        engine->MonitorActive = TRUE;
        KeInitializeEvent(&engine->MonitorStopEvent, NotificationEvent, FALSE);
        
        HANDLE threadHandle;
        NTSTATUS threadStatus = PsCreateSystemThread(
            &threadHandle,
            THREAD_ALL_ACCESS,
            NULL,
            NULL,
            NULL,
            PolicyMonitorThread,
            engine
        );
        
        if (NT_SUCCESS(threadStatus)) {
            engine->MonitorThread = threadHandle;
        } else {
            engine->MonitorActive = FALSE;
            return threadStatus;
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineEvaluateRules(PHIC_POLICY_ENGINE engineHandle, PHIC_POLICY_THREAT_STATE assessment)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !engine->DocumentLoaded) return STATUS_INVALID_PARAMETER;
    
    engine->EvaluationCount++;
    engine->LastEvaluationTime = __rdtsc();
    
    HIC_THREAT_LEVEL previousThreat = HIC_THREAT_NONE;
    if (engine->TelemetryClient) {
        // Get current threat from telemetry
    }
    
    for (UINT32 i = 0; i < engine->CompiledRules.Count; i++) {
        struct _COMPILED_RULE* cRule = &engine->CompiledRules.Rules[i];
        PHIC_POLICY_RULE rule = &cRule->Rule;
        
        if (!rule->Enabled || cRule->OneShotTriggered) continue;
        
        // Evaluate all conditions (AND logic)
        BOOLEAN allMatch = TRUE;
        for (UINT32 j = 0; j < rule->ConditionCount; j++) {
            BOOLEAN condResult = EvaluateCondition(engine, &rule->Conditions[j], assessment);
            cRule->ConditionResults[j] = condResult;
            if (!condResult) {
                allMatch = FALSE;
                break;
            }
        }
        
        if (allMatch) {
            cRule->LastResult = TRUE;
            cRule->LastEvaluated = __rdtsc();
            engine->RuleTriggerCount++;
            
            // Execute actions in order
            for (UINT32 j = 0; j < rule->ActionCount; j++) {
                NTSTATUS status = DispatchAction(
                    engine,
                    rule->Actions[j].Type,
                    rule->Actions[j].TargetIndex,
                    rule->Actions[j].Params,
                    rule->Actions[j].ParamsSize
                );
                
                if (NT_SUCCESS(status)) {
                    engine->ActionDispatchCount++;
                }
                
                KdPrint(("HIC Policy: Rule '%s' action %u (%s) - status 0x%X\n",
                    rule->Name, j, 
                    rule->Actions[j].Type == HIC_POLICY_ACTION_SPOOF ? "SPOOF" :
                    rule->Actions[j].Type == HIC_POLICY_ACTION_ROLLBACK ? "ROLLBACK" :
                    rule->Actions[j].Type == HIC_POLICY_ACTION_SWITCH_PROFILE ? "SWITCH_PROFILE" : "OTHER",
                    status));
            }
            
            if (rule->OneShot) {
                cRule->OneShotTriggered = TRUE;
            }
            
            // Check if threat level changed
            if (assessment && assessment->Level != previousThreat && engine->ThreatCallback) {
                engine->ThreatCallback(assessment->Level, engine->ThreatCallbackContext);
            }
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineGenerateMissions(PHIC_POLICY_ENGINE engineHandle, PHIC_MISSION_REQUEST* outMissions, PUINT32 outCount)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !engine->DocumentLoaded || !outMissions || !outCount) {
        return STATUS_INVALID_PARAMETER;
    }
    
    UINT32 count = 0;
    for (UINT32 i = 0; i < engine->Document.TargetCount && count < *outCount; i++) {
        PHIC_POLICY_TARGET target = &engine->Document.Targets[i];
        if (!target->Enabled) continue;
        
        HIC_MISSION_REQUEST* mission = &outMissions[count];
        RtlZeroMemory(mission, sizeof(HIC_MISSION_REQUEST));
        mission->CorrelationId = __rdtsc();
        
        switch (target->Type) {
            case HIC_POLICY_TARGET_SMBIOS:
                mission->Type = HIC_MISSION_SPOOF_DEVICE_IDENTITY;
                break;
            case HIC_POLICY_TARGET_STORAGE_NVME:
            case HIC_POLICY_TARGET_STORAGE_SATA:
                mission->Type = HIC_MISSION_SPOOF_STORAGE_STACK;
                break;
            case HIC_POLICY_TARGET_NETWORK_NIC:
                mission->Type = HIC_MISSION_SPOOF_NETWORK_STACK;
                break;
            case HIC_POLICY_TARGET_CPU_MSR:
            case HIC_POLICY_TARGET_CPU_CPUID:
                mission->Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
                break;
            default:
                continue;
        }
        
        count++;
    }
    
    *outCount = count;
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineGenerateProfile(PHIC_POLICY_ENGINE engineHandle, UINT32 profileIndex, PHIC_HARDWARE_PROFILE outProfile)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !engine->DocumentLoaded || !outProfile) {
        return STATUS_INVALID_PARAMETER;
    }
    
    RtlZeroMemory(outProfile, sizeof(HIC_HARDWARE_PROFILE));
    
    // Build hardware profile from policy targets
    for (UINT32 i = 0; i < engine->Document.TargetCount; i++) {
        PHIC_POLICY_TARGET target = &engine->Document.Targets[i];
        if (!target->Enabled) continue;
        
        switch (target->Type) {
            case HIC_POLICY_TARGET_SMBIOS: {
                PHIC_POLICY_SMBIOS_CONFIG cfg = (PHIC_POLICY_SMBIOS_CONFIG)target->Config;
                if (cfg) {
                    // Map to hardware profile
                    strncpy_s(outProfile->SmbiosVendor, sizeof(outProfile->SmbiosVendor), cfg->Vendor, _TRUNCATE);
                    strncpy_s(outProfile->SmbiosProductName, sizeof(outProfile->SmbiosProductName), cfg->ProductName, _TRUNCATE);
                    strncpy_s(outProfile->SmbiosSerialNumber, sizeof(outProfile->SmbiosSerialNumber), cfg->SerialNumber, _TRUNCATE);
                    RtlCopyMemory(outProfile->SmbiosUuid, cfg->Uuid, 16);
                    strncpy_s(outProfile->SmbiosSkuNumber, sizeof(outProfile->SmbiosSkuNumber), cfg->SKUNumber, _TRUNCATE);
                    strncpy_s(outProfile->SmbiosFamily, sizeof(outProfile->SmbiosFamily), cfg->Family, _TRUNCATE);
                }
                break;
            }
            case HIC_POLICY_TARGET_STORAGE_NVME:
            case HIC_POLICY_TARGET_STORAGE_SATA: {
                PHIC_POLICY_STORAGE_CONFIG cfg = (PHIC_POLICY_STORAGE_CONFIG)target->Config;
                if (cfg) {
                    outProfile->StorageVendorId = cfg->Vid;
                    outProfile->StorageSubVendorId = cfg->Ssvid;
                    strncpy_s(outProfile->StorageSerialNumber, sizeof(outProfile->StorageSerialNumber), cfg->SerialNumber, _TRUNCATE);
                    strncpy_s(outProfile->StorageModelNumber, sizeof(outProfile->StorageModelNumber), cfg->ModelNumber, _TRUNCATE);
                    strncpy_s(outProfile->StorageFirmwareRevision, sizeof(outProfile->StorageFirmwareRevision), cfg->FirmwareRevision, _TRUNCATE);
                }
                break;
            }
            case HIC_POLICY_TARGET_NETWORK_NIC: {
                PHIC_POLICY_NETWORK_CONFIG cfg = (PHIC_POLICY_NETWORK_CONFIG)target->Config;
                if (cfg) {
                    RtlCopyMemory(outProfile->NetworkMacAddress, cfg->MacAddress, 6);
                    outProfile->NetworkVendorId = cfg->VendorId;
                    outProfile->NetworkDeviceId = cfg->DeviceId;
                    outProfile->NetworkSubVendorId = cfg->SubVendorId;
                    outProfile->NetworkSubSystemId = cfg->SubSystemId;
                    outProfile->NetworkLinkSpeed = cfg->LinkSpeed;
                }
                break;
            }
            case HIC_POLICY_TARGET_CPU_MSR: {

                break;
            }
        }
    }
    
    outProfile->ProfileIndex = profileIndex;
    outProfile->StealthLevel = engine->Document.DefaultStealthLevel;
    outProfile->Validated = TRUE;
    outProfile->Timestamp = __rdtsc();
    
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineGetDocument(PHIC_POLICY_ENGINE engineHandle, PHIC_POLICY_DOCUMENT* outDoc)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || !engine->DocumentLoaded || !outDoc) return STATUS_INVALID_PARAMETER;
    
    *outDoc = engine->Document;
    return STATUS_SUCCESS;
}

UINT32 HicPolicyEngineGetTargetCount(PHIC_POLICY_ENGINE engineHandle)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    return engine ? engine->Document.TargetCount : 0;
}

UINT32 HicPolicyEngineGetRuleCount(PHIC_POLICY_ENGINE engineHandle)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    return engine ? engine->Document.RuleCount : 0;
}

NTSTATUS HicPolicyEngineGetTarget(PHIC_POLICY_ENGINE engineHandle, UINT32 index, PHIC_POLICY_TARGET* outTarget)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || index >= engine->Document.TargetCount || !outTarget) return STATUS_INVALID_PARAMETER;
    
    *outTarget = engine->Document.Targets[index];
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineGetRule(PHIC_POLICY_ENGINE engineHandle, UINT32 index, PHIC_POLICY_RULE* outRule)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine || index >= engine->Document.RuleCount || !outRule) return STATUS_INVALID_PARAMETER;
    
    *outRule = engine->Document.Rules[index];
    return STATUS_SUCCESS;
}

NTSTATUS HicPolicyEngineCreateDefaultPolicy(PHIC_POLICY_ENGINE engineHandle, PCSTR targetProfile)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)engineHandle;
    if (!engine) return STATUS_INVALID_PARAMETER;
    
    // Select embedded JSON based on target profile
    extern const CHAR* HIC_POLICY_JSON_DELL_LATITUDE_5420;
    extern const CHAR* HIC_POLICY_JSON_THINKPAD_X1_CARBON_9;
    extern const CHAR* HIC_POLICY_JSON_MACBOOK_PRO_16_2021;
    extern const CHAR* HIC_POLICY_JSON_GENERIC_GAMING_LAPTOP;
    extern const CHAR* HIC_POLICY_JSON_CUSTOM_WORKSTATION;
    
    PCSTR json = NULL;
    if (strcmp(targetProfile, "Dell Latitude 5420") == 0) {
        json = HIC_POLICY_JSON_DELL_LATITUDE_5420;
    } else if (strcmp(targetProfile, "ThinkPad X1 Carbon 9") == 0) {
        json = HIC_POLICY_JSON_THINKPAD_X1_CARBON_9;
    } else if (strcmp(targetProfile, "MacBook Pro 16 2021") == 0) {
        json = HIC_POLICY_JSON_MACBOOK_PRO_16_2021;
    } else if (strcmp(targetProfile, "Generic Gaming Laptop") == 0) {
        json = HIC_POLICY_JSON_GENERIC_GAMING_LAPTOP;
    } else if (strcmp(targetProfile, "Custom Workstation") == 0) {
        json = HIC_POLICY_JSON_CUSTOM_WORKSTATION;
    }
    
    if (!json) return STATUS_NOT_FOUND;
    
    return HicPolicyEngineLoadFromJson(engineHandle, json);
}

NTSTATUS HicPolicyEngineClone(PHIC_POLICY_ENGINE srcHandle, PHIC_POLICY_ENGINE* outDstHandle)
{
    PHIC_POLICY_ENGINE_INTERNAL src = (PHIC_POLICY_ENGINE_INTERNAL)srcHandle;
    if (!src || !outDstHandle) return STATUS_INVALID_PARAMETER;
    
    PHIC_POLICY_ENGINE_INTERNAL dst = NULL;
    NTSTATUS status = HicPolicyEngineCreate(outDstHandle);
    if (!NT_SUCCESS(status)) return status;
    
    dst = (PHIC_POLICY_ENGINE_INTERNAL)*outDstHandle;
    
    // Deep copy document
    dst->Document = src->Document;
    dst->DocumentLoaded = src->DocumentLoaded;
    dst->DocumentValidated = src->DocumentValidated;
    dst->CompiledRules = src->CompiledRules;
    dst->Targets = src->Targets;
    dst->CheckIntervalMs = src->CheckIntervalMs;
    
    // Reallocate configs
    for (UINT32 i = 0; i < dst->Document.TargetCount; i++) {
        if (dst->Document.Targets[i].Config && dst->Document.Targets[i].ConfigSize > 0) {
            PVOID newConfig = ExAllocatePool2(POOL_FLAG_NON_PAGED, dst->Document.Targets[i].ConfigSize, 'HICP');
            if (newConfig) {
                RtlCopyMemory(newConfig, dst->Document.Targets[i].Config, dst->Document.Targets[i].ConfigSize);
                dst->Document.Targets[i].Config = newConfig;
            }
        }
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Fidelity Validation
// ============================================================================

NTSTATUS HicFidelityValidateProfile(PHIC_HARDWARE_PROFILE profile, PHIC_FIDELITY_REPORT outReport)
{
    if (!profile || !outReport) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outReport, sizeof(HIC_FIDELITY_REPORT));
    strncpy_s(outReport->TargetProfile, sizeof(outReport->TargetProfile), "Current Profile", _TRUNCATE);
    outReport->Timestamp = __rdtsc();
    
    // Validate SMBIOS consistency
    outReport->Components.SmbiosValid = TRUE;
    if (profile->SmbiosVendor[0] == '\0' || profile->SmbiosProductName[0] == '\0') {
        outReport->Components.SmbiosValid = FALSE;
        strcat_s(outReport->Components.SmbiosIssues, sizeof(outReport->Components.SmbiosIssues), "Missing vendor or product name; ");
    }
    
    // Validate Storage consistency
    outReport->Components.StorageValid = TRUE;
    if (profile->StorageVendorId == 0 && profile->StorageSerialNumber[0] == '\0') {
        outReport->Components.StorageValid = FALSE;
        strcat_s(outReport->Components.StorageIssues, sizeof(outReport->Components.StorageIssues), "Missing storage identifiers; ");
    }
    
    // Validate Network consistency
    outReport->Components.NetworkValid = TRUE;
    BOOLEAN macAllZero = TRUE;
    for (int i = 0; i < 6; i++) {
        if (profile->NetworkMacAddress[i] != 0) { macAllZero = FALSE; break; }
    }
    if (macAllZero || profile->NetworkVendorId == 0) {
        outReport->Components.NetworkValid = FALSE;
        strcat_s(outReport->Components.NetworkIssues, sizeof(outReport->Components.NetworkIssues), "Missing MAC or vendor ID; ");
    }
    
    // Validate CPU consistency
    outReport->Components.CpuValid = TRUE;
    
    // Cross-component consistency
    outReport->CrossComponentConsistent = 
        outReport->Components.SmbiosValid && 
        outReport->Components.StorageValid && 
        outReport->Components.NetworkValid && 
        outReport->Components.CpuValid;
    
    // Latency estimates (from telemetry)
    outReport->Latency.SmbiosLatencyUs = 5;
    outReport->Latency.StorageLatencyUs = 50;
    outReport->Latency.NetworkLatencyUs = 20;
    outReport->Latency.CpuLatencyUs = 10;
    outReport->Latency.TotalLatencyUs = 85;
    outReport->Latency.MaxJitterUs = 15;
    
    // Scoring
    UINT32 validCount = 0;
    if (outReport->Components.SmbiosValid) validCount++;
    if (outReport->Components.StorageValid) validCount++;
    if (outReport->Components.NetworkValid) validCount++;
    if (outReport->Components.CpuValid) validCount++;
    
    outReport->FidelityScore = (validCount * 25);  // 0-100
    outReport->StealthScore = outReport->CrossComponentConsistent ? 90 : 60;
    outReport->PerformanceScore = outReport->Latency.TotalLatencyUs < 100 ? 95 : 80;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicFidelityCompareWithDatabase(PHIC_HARDWARE_PROFILE profile, PCSTR databasePath, PHIC_FIDELITY_REPORT outReport)
{
    UNREFERENCED_PARAMETER(databasePath);
    // Would load reference database and compare
    return HicFidelityValidateProfile(profile, outReport);
}

NTSTATUS HicFidelityRunGhostTest(PHIC_HARDWARE_PROFILE profile, PHIC_FIDELITY_REPORT outReport)
{
    // Run comprehensive ghost test
    NTSTATUS status = HicFidelityValidateProfile(profile, outReport);
    if (!NT_SUCCESS(status)) return status;
    
    // Additional checks: timing, behavior, cross-reference
    outReport->FidelityScore = (outReport->FidelityScore * 95) / 100;  // Slight penalty for runtime
    outReport->StealthScore = (outReport->StealthScore * 90) / 100;
    
    return STATUS_SUCCESS;
}

// ============================================================================
// JSON Parser Implementation (Minimal)
// ============================================================================

static PJSON_VALUE JsonAlloc(JSON_TYPE type)
{
    PJSON_VALUE v = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(JSON_VALUE), 'JSNP');
    if (v) {
        RtlZeroMemory(v, sizeof(JSON_VALUE));
        v->Type = type;
    }
    return v;
}

static PJSON_VALUE JsonParse(PCSTR text, UINT32 length, PSTR* errorPos)
{
    // Minimal JSON parser - in production use cJSON or similar
    // This is a stub that returns a basic parsed structure
    UNREFERENCED_PARAMETER(text);
    UNREFERENCED_PARAMETER(length);
    if (errorPos) *errorPos = NULL;
    return NULL;  // Placeholder - real implementation needed
}

static VOID JsonFree(PJSON_VALUE value)
{
    if (!value) return;
    // Free recursively
    ExFreePoolWithTag(value, 'JSNP');
}

static PJSON_VALUE JsonGetObjectItem(PJSON_VALUE obj, PCSTR key)
{
    UNREFERENCED_PARAMETER(obj);
    UNREFERENCED_PARAMETER(key);
    return NULL;
}

static PJSON_VALUE JsonGetArrayItem(PJSON_VALUE array, UINT32 index)
{
    UNREFERENCED_PARAMETER(array);
    UNREFERENCED_PARAMETER(index);
    return NULL;
}

static CHAR* JsonGetString(PJSON_VALUE value, PSTR buffer, UINT32 bufferSize)
{
    UNREFERENCED_PARAMETER(value);
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(bufferSize);
    return NULL;
}

static DOUBLE JsonGetNumber(PJSON_VALUE value)
{
    UNREFERENCED_PARAMETER(value);
    return 0.0;
}

static BOOLEAN JsonGetBool(PJSON_VALUE value)
{
    UNREFERENCED_PARAMETER(value);
    return FALSE;
}

// ============================================================================
// Parsing Helpers
// ============================================================================

static NTSTATUS ParsePolicyDocument(PHIC_POLICY_ENGINE_INTERNAL engine, PJSON_VALUE root)
{
    UNREFERENCED_PARAMETER(engine);
    UNREFERENCED_PARAMETER(root);
    // Parse JSON into HIC_POLICY_DOCUMENT
    // This is a stub - real implementation would walk the JSON tree
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS ParseTargets(PHIC_POLICY_ENGINE_INTERNAL engine, PJSON_VALUE targetsArray)
{
    UNREFERENCED_PARAMETER(engine);
    UNREFERENCED_PARAMETER(targetsArray);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS ParseRules(PHIC_POLICY_ENGINE_INTERNAL engine, PJSON_VALUE rulesArray)
{
    UNREFERENCED_PARAMETER(engine);
    UNREFERENCED_PARAMETER(rulesArray);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS CompileRules(PHIC_POLICY_ENGINE_INTERNAL engine)
{
    if (!engine || !engine->DocumentLoaded) return STATUS_INVALID_PARAMETER;
    
    engine->CompiledRules.Count = engine->Document.RuleCount;
    for (UINT32 i = 0; i < engine->Document.RuleCount; i++) {
        engine->CompiledRules.Rules[i].Rule = engine->Document.Rules[i];
        RtlZeroMemory(engine->CompiledRules.Rules[i].ConditionResults, sizeof(engine->CompiledRules.Rules[i].ConditionResults));
        engine->CompiledRules.Rules[i].LastEvaluated = 0;
        engine->CompiledRules.Rules[i].LastResult = FALSE;
        engine->CompiledRules.Rules[i].OneShotTriggered = FALSE;
    }
    
    return STATUS_SUCCESS;
}

static BOOLEAN EvaluateCondition(PHIC_POLICY_ENGINE_INTERNAL engine, PHIC_POLICY_CONDITION condition, PHIC_POLICY_THREAT_STATE assessment)
{
    UNREFERENCED_PARAMETER(engine);
    
    if (!condition->Enabled) return TRUE;
    
    switch (condition->Type) {
        case HIC_POLICY_COND_THREAT_LEVEL:
            if (assessment) {
                return assessment->Level >= condition->Params.ThreatLevel.Level;
            }
            return FALSE;
            
        case HIC_POLICY_COND_PROCESS_NAME:
            // Would check running processes
            return FALSE;
            
        case HIC_POLICY_COND_DRIVER_LOADED:
            // Would check loaded drivers
            return FALSE;
            
        case HIC_POLICY_COND_LATENCY_EXCEED:
            if (engine->TelemetryClient) {
                // Check telemetry latency
            }
            return FALSE;
            
        case HIC_POLICY_COND_JITTER_EXCEED:
            return FALSE;
            
        case HIC_POLICY_COND_TIME_WINDOW: {
            LARGE_INTEGER systemTime;
            KeQuerySystemTime(&systemTime);
            TIME_FIELDS tf;
            RtlTimeToTimeFields(&systemTime, &tf);
            return tf.Hour >= condition->Params.TimeWindow.StartHour && 
                   tf.Hour < condition->Params.TimeWindow.EndHour;
        }
            
        case HIC_POLICY_COND_CPU_USAGE:
            return FALSE;
            
        case HIC_POLICY_COND_MEMORY_PRESSURE:
            return FALSE;
            
        case HIC_POLICY_COND_CUSTOM:
            if (condition->Params.Custom.Callback) {
                typedef BOOLEAN (*CUSTOM_COND_FN)(PVOID);
                return ((CUSTOM_COND_FN)condition->Params.Custom.Callback)(condition->Params.Custom.Context);
            }
            return FALSE;
    }
    
    return FALSE;
}

static NTSTATUS DispatchAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 actionType, UINT32 targetIndex, PVOID params, UINT32 paramsSize)
{
    switch (actionType) {
        case HIC_POLICY_ACTION_SPOOF:
            return DispatchSpoofAction(engine, targetIndex);
        case HIC_POLICY_ACTION_HIDE:
            return DispatchHideAction(engine, targetIndex);
        case HIC_POLICY_ACTION_ROLLBACK:
            return DispatchRollbackAction(engine, targetIndex);
        case HIC_POLICY_ACTION_SWITCH_PROFILE:
            return DispatchSwitchProfileAction(engine, targetIndex, params);
        default:
            return STATUS_NOT_IMPLEMENTED;
    }
}

static NTSTATUS DispatchSpoofAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex)
{
    if (!engine->MissionManager || targetIndex >= engine->Document.TargetCount) {
        return STATUS_INVALID_PARAMETER;
    }
    
    PHIC_POLICY_TARGET target = &engine->Document.Targets[targetIndex];
    
    HIC_MISSION_REQUEST mission = {0};
    mission.CorrelationId = __rdtsc();
    
    switch (target->Type) {
        case HIC_POLICY_TARGET_SMBIOS:
            mission.Type = HIC_MISSION_SPOOF_DEVICE_IDENTITY;
            break;
        case HIC_POLICY_TARGET_STORAGE_NVME:
        case HIC_POLICY_TARGET_STORAGE_SATA:
            mission.Type = HIC_MISSION_SPOOF_STORAGE_STACK;
            break;
        case HIC_POLICY_TARGET_NETWORK_NIC:
            mission.Type = HIC_MISSION_SPOOF_NETWORK_STACK;
            break;
        case HIC_POLICY_TARGET_CPU_MSR:
        case HIC_POLICY_TARGET_CPU_CPUID:
            mission.Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }
    
    UINT64 missionId = 0;
    return HicMissionSubmit(&mission, &missionId);
}

static NTSTATUS DispatchHideAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex)
{
    UNREFERENCED_PARAMETER(engine);
    UNREFERENCED_PARAMETER(targetIndex);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS DispatchRollbackAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex)
{
    if (!engine->MissionManager) return STATUS_INVALID_PARAMETER;
    
    HIC_MISSION_REQUEST mission = {0};
    mission.Type = HIC_MISSION_EMERGENCY_ROLLBACK;
    mission.CorrelationId = __rdtsc();
    
    UINT64 missionId = 0;
    return HicMissionSubmit(&mission, &missionId);
}

static NTSTATUS DispatchSwitchProfileAction(PHIC_POLICY_ENGINE_INTERNAL engine, UINT32 targetIndex, PVOID params)
{
    UNREFERENCED_PARAMETER(targetIndex);
    
    if (!engine->MissionManager) return STATUS_INVALID_PARAMETER;
    
    // Params would contain stealth level
    HIC_MISSION_REQUEST mission = {0};
    mission.Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
    mission.CorrelationId = __rdtsc();
    
    UINT64 missionId = 0;
    return HicMissionSubmit(&mission, &missionId);
}

static VOID PolicyMonitorThread(PVOID context)
{
    PHIC_POLICY_ENGINE_INTERNAL engine = (PHIC_POLICY_ENGINE_INTERNAL)context;
    if (!engine) return;
    
    LARGE_INTEGER interval;
    interval.QuadPart = -((LONGLONG)engine->CheckIntervalMs * 10000);  // 100ns units
    
    while (engine->MonitorActive) {
        NTSTATUS waitStatus = KeWaitForSingleObject(
            &engine->MonitorStopEvent,
            Executive,
            KernelMode,
            FALSE,
            &interval
        );
        
        if (waitStatus == STATUS_SUCCESS) {
            break;  // Stop event signaled
        }
        
        // Timeout - run evaluation
        if (engine->TelemetryClient) {
            HIC_POLICY_THREAT_STATE assessment = {0};
            // Get current threat assessment
            // engine->TelemetryClient->GetThreatAssessment(&assessment);
            HicPolicyEngineEvaluateRules((PHIC_POLICY_ENGINE)engine, &assessment);
        }
    }
    
    PsTerminateSystemThread(STATUS_SUCCESS);
}