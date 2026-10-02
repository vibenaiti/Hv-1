// ============================================================================
// hv_synthesis.h — Polymorphic Engine 2.0

// ============================================================================
#pragma once

#include "hvcore.h"

// ============================================================================
// Synthesis Constants
// ============================================================================
#define HV_SYNTHESIS_MAGIC       0x53594E54  // 'SYNT'
#define HV_SYNTHESIS_VERSION     2

// Template Types
#define HV_SYNTH_TEMPLATE_AES        0
#define HV_SYNTH_TEMPLATE_SHA        1
#define HV_SYNTH_TEMPLATE_RSA        2
#define HV_SYNTH_TEMPLATE_ECDH       3
#define HV_SYNTH_TEMPLATE_SPOOF      4
#define HV_SYNTH_TEMPLATE_CUSTOM     0xFF

// ============================================================================
// IR (Intermediate Representation) Structures
// ============================================================================
#define HV_SYNTH_IR_MAX_OPS      256
#define HV_SYNTH_IR_MAX_VARS     64
#define HV_SYNTH_IR_MAX_BLOCKS   32

typedef enum _HV_SYNTH_IR_OP_TYPE {
    HV_SYNTH_IR_OP_MOV      = 0,
    HV_SYNTH_IR_OP_ADD      = 1,
    HV_SYNTH_IR_OP_SUB      = 2,
    HV_SYNTH_IR_OP_XOR      = 3,
    HV_SYNTH_IR_OP_AND      = 4,
    HV_SYNTH_IR_OP_OR       = 5,
    HV_SYNTH_IR_OP_SHL      = 6,
    HV_SYNTH_IR_OP_SHR      = 7,
    HV_SYNTH_IR_OP_ROL      = 8,
    HV_SYNTH_IR_OP_ROR      = 9,
    HV_SYNTH_IR_OP_CMP      = 10,
    HV_SYNTH_IR_OP_JMP      = 11,
    HV_SYNTH_IR_OP_JZ       = 12,
    HV_SYNTH_IR_OP_JNZ      = 13,
    HV_SYNTH_IR_OP_CALL     = 14,
    HV_SYNTH_IR_OP_RET      = 15,
    HV_SYNTH_IR_OP_PUSH     = 16,
    HV_SYNTH_IR_OP_POP      = 17,
    HV_SYNTH_IR_OP_CUSTOM   = 0xFF,
} HV_SYNTH_IR_OP_TYPE;

typedef struct _HV_SYNTH_IR_OP {
    HV_SYNTH_IR_OP_TYPE Type;
    UINT32 OperandCount;
    UINT64 Operands[4];
    UINT32 Flags;
} HV_SYNTH_IR_OP, *PHV_SYNTH_IR_OP;

typedef struct _HV_SYNTH_IR_BLOCK {
    UINT32 BlockId;
    UINT32 OpCount;
    HV_SYNTH_IR_OP Ops[HV_SYNTH_IR_MAX_OPS];
    UINT32 SuccessorCount;
    UINT32 Successors[4];
} HV_SYNTH_IR_BLOCK, *PHV_SYNTH_IR_BLOCK;

typedef struct _HV_SYNTH_IR_VAR {
    UINT32 VarId;
    UINT32 Size;
    UINT32 Type;  // 0=reg, 1=mem, 2=imm, 3=stack
    UINT64 InitialValue;
} HV_SYNTH_IR_VAR, *PHV_SYNTH_IR_VAR;

typedef struct _HV_SYNTH_IR {
    UINT32 Magic;
    UINT32 Version;
    UINT32 BlockCount;
    UINT32 VarCount;
    HV_SYNTH_IR_BLOCK Blocks[HV_SYNTH_IR_MAX_BLOCKS];
    HV_SYNTH_IR_VAR Vars[HV_SYNTH_IR_MAX_VARS];
    UINT32 EntryBlock;
    UINT32 ExitBlock;
    UINT32 EntryPoint;
} HV_SYNTH_IR, *PHV_SYNTH_IR;

// ============================================================================
// Template Definitions
// ============================================================================
#define HV_SYNTH_MAX_TEMPLATES  16

typedef struct _HV_SYNTH_TEMPLATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Type;  // HV_SYNTH_TEMPLATE_*
    CHAR   Name[64];
    CHAR   Description[256];
    UINT32 IrBlockCount;
    UINT32 VarCount;
    UINT32 Complexity;  // 1-10
    UINT32 Entropy;     // Entropy score for mutation
} HV_SYNTH_TEMPLATE, *PHV_SYNTH_TEMPLATE;

typedef struct _HV_SYNTH_ROUTINE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 TemplateId;
    UINT32 InstanceId;
    PVOID CodeVa;
    UINT64 CodePa;
    UINT32 CodeSize;
    UINT32 Seed;
    UINT64 CreatedTimestamp;
    UINT32 MutationCount;
    BOOLEAN Verified;
    UINT64 LastVerification;
    UINT64 ExecutionCount;
    UINT64 TotalCycles;
} HV_SYNTH_ROUTINE, *PHV_SYNTH_ROUTINE;

#define HV_SYNTH_MAX_ROUTINES  256

// ============================================================================
// Synthesis State
// ============================================================================
typedef struct _HV_SYNTHESIS_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    
    // Templates
    UINT32 TemplateCount;
    HV_SYNTH_TEMPLATE Templates[16];
    
    // Active Routines
    HV_SYNTH_ROUTINE Routines[256];
    UINT32 RoutineCount;
    
    // Mutation
    UINT32 MutationSeed;
    UINT64 LastMutation;
    UINT32 MutationInterval;
    UINT32 MutationRate;
    BOOLEAN AutoMutateEnabled;
    
    // Self-test
    BOOLEAN SelfTestEnabled;
    UINT32 SelfTestInterval;
    UINT64 LastSelfTest;
    UINT32 SelfTestPassCount;
    UINT32 SelfTestFailCount;
    
    // Entropy
    UINT64 EntropyPool[16];
    UINT32 EntropyIndex;
    
} HV_SYNTHESIS_STATE, *PHV_SYNTHESIS_STATE;

// ============================================================================
// Synthesis Config (must come before API declarations)
// ============================================================================
typedef struct _HV_SYNTHESIS_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    UINT32 MutationInterval;
    UINT32 MutationRate;
    BOOLEAN AutoMutateEnabled;
    BOOLEAN SelfTestEnabled;
    UINT32 SelfTestInterval;
    UINT32 MaxRoutines;
} HV_SYNTHESIS_CONFIG, *PHV_SYNTHESIS_CONFIG;

// ============================================================================
// Synthesis API
// ============================================================================
NTSTATUS HvSynthesisGlobalInit(VOID);
VOID HvSynthesisGlobalCleanup(VOID);
NTSTATUS HvSynthesisVcpuInit(PVCPU vcpu);
VOID HvSynthesisVcpuCleanup(PVCPU vcpu);

NTSTATUS HvSynthesisGenerate(const HV_SYNTH_TEMPLATE* template, PHV_SYNTH_IR* outIr);
NTSTATUS HvSynthesisCompile(const HV_SYNTH_IR* ir, PVOID* outCodeVa, PUINT64 outCodePa, PUINT32 outCodeSize);
NTSTATUS HvSynthesisMutate(PVCPU vcpu, UINT32 routineIndex);
NTSTATUS HvSynthesisVerify(PVCPU vcpu, UINT32 routineIndex);
NTSTATUS HvSynthesisSelfTest(VOID);

NTSTATUS HvSynthesisRegisterTemplate(const HV_SYNTH_TEMPLATE* template);
NTSTATUS HvSynthesisUnregisterTemplate(UINT32 templateId);
NTSTATUS HvSynthesisInstantiate(UINT32 templateId, PVOID* outCodeVa, PUINT64 outCodePa, PUINT32 outCodeSize);
NTSTATUS HvSynthesisMutateRoutine(UINT32 routineIndex, UINT32 seed);
NTSTATUS HvSynthesisVerifyRoutine(UINT32 routineIndex);
NTSTATUS HvSynthesisSelfTest(VOID);

VOID HvSynthesisGetState(PVOID out);
NTSTATUS HvSynthesisSetConfig(const HV_SYNTHESIS_CONFIG* config);