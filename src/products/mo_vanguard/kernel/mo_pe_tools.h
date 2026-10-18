#pragma once

// Incluir exatamente uma das cabecalhas WDK kernel. Se o cliente ja incluiu
// <ntddk.h> ou <ntifs.h>, nao forcamos outra para evitar redefinicoes de
// PEPROCESS/PETHREAD.
#if !defined(_NTDDK_) && !defined(_NTIFS_)
#include <ntddk.h>
#endif

#include <ntimage.h>

// Ferramentas minimas de parsing PE para inspectionar drivers alvo em memoria.
// Usadas apenas para leitura; nao modificam o binario mapeado.

_IRQL_requires_max_(APC_LEVEL)
_Ret_maybenull_
PIMAGE_NT_HEADERS64
MoPeImageNtHeader(
    _In_ ULONG_PTR ImageBase);

_IRQL_requires_max_(APC_LEVEL)
_Ret_maybenull_
PVOID
MoPeRvaToVa(
    _In_ ULONG_PTR ImageBase,
    _In_ ULONG Rva);

_IRQL_requires_max_(APC_LEVEL)
_Ret_maybenull_
PVOID
MoPeFindExportByName(
    _In_ ULONG_PTR ImageBase,
    _In_ PCCH ExportName);

_IRQL_requires_max_(APC_LEVEL)
NTSTATUS
MoPeGetSectionBounds(
    _In_ ULONG_PTR ImageBase,
    _In_ PCCH SectionName,
    _Out_ PULONG_PTR SectionVa,
    _Out_ PULONG SectionSize);
