// ============================================================================
// hv_hot_path.h — Deterministic hot-path contracts (PHASE: DETERMINISTIC HOT-PATH)
//
// Objetivo: garantir que o hot path do VM-exit seja:
//   - escalar puro (GPRs apenas, sem XMM/YMM)
//   - cache-line aligned (64 bytes)
//   - previsível em tempo de execução (mínimo de branches)
//   - insensível a otimizações agressivas do compilador
//
// Toolchain: MSVC x64 kernel (/kernel). Não usamos __attribute__ (GCC);
// usamos os pragmas e declspec equivalentes da Microsoft.
// ============================================================================
#pragma once

#include <ntddk.h>

// Cache line size para x86/x64 moderno.
#define HV_CACHE_LINE_SIZE 64

// Alinhamento de cache line para estruturas críticas.
#define HV_CACHE_ALIGN __declspec(align(HV_CACHE_LINE_SIZE))

// Evita inlining de helpers frios chamados pelo hot path.
// O hot path em si NÃO deve ser inlined em callers grandes para preservar
// o modelo de registradores; helpers de medição ficam static no arquivo.
#define HV_NO_INLINE __declspec(noinline)

// Garante que uma função tenha frame pointer e não sofra otimizações globais
// que reordenen instruções de forma imprevisível.
// Aplica-se apenas ao arquivo .c onde for colocado via #pragma optimize.
#define HV_HOT_PATH_PRAGMA_BEGIN \
    __pragma(optimize("g", off)) \
    __pragma(optimize("y", on))  \
    __pragma(optimize("t", on))

#define HV_HOT_PATH_PRAGMA_END \
    __pragma(optimize("", on))

// Barreira de compilador leve: impensa reordenação sem serializar pipeline.
#define HV_COMPILER_BARRIER() _ReadWriteBarrier()

// C_ASSERT para garantir tamanhos múltiplos de cache line quando apropriado.
#define HV_CACHE_LINE_ASSERT(type) C_ASSERT(sizeof(type) % HV_CACHE_LINE_SIZE == 0)

// Máscaras para branchless programming.
// Condição verdadeira: mask = ~0ULL; falsa: mask = 0.
#define HV_BRANCHLESS_MASK(cond) ((UINT64)(-(LONG64)(!!(cond))))

// Seleção branchless: retorna a se mask=~0ULL, senão b.
#define HV_SELECT(mask, a, b) (((UINT64)(a) & (mask)) | ((UINT64)(b) & ~(mask)))

// Clamp branchless de um UINT64 entre min e max.
#define HV_CLAMP_U64(v, lo, hi) \
    ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

// Mínimo/máximo branchless usando mascaras (cuidado com avaliação dupla).
#define HV_MIN_U64(a, b) HV_SELECT(HV_BRANCHLESS_MASK((a) > (b)), (b), (a))
#define HV_MAX_U64(a, b) HV_SELECT(HV_BRANCHLESS_MASK((a) < (b)), (b), (a))
