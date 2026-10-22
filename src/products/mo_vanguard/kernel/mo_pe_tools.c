#include "mo_pe_tools.h"

_Use_decl_annotations_
PIMAGE_NT_HEADERS64
MoPeImageNtHeader(ULONG_PTR ImageBase)
{
    PIMAGE_DOS_HEADER dos;
    PIMAGE_NT_HEADERS64 nt;

    if (ImageBase == 0 || ImageBase > MAXULONG_PTR - PAGE_SIZE) {
        return NULL;
    }

    dos = (PIMAGE_DOS_HEADER)ImageBase;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return NULL;
    }

    nt = (PIMAGE_NT_HEADERS64)(ImageBase + (ULONG)dos->e_lfanew);
    if ((ULONG_PTR)nt < ImageBase) {
        return NULL;
    }

    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return NULL;
    }

    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) {
        return NULL;
    }

    return nt;
}

_Use_decl_annotations_
PVOID
MoPeRvaToVa(ULONG_PTR ImageBase, ULONG Rva)
{
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_SECTION_HEADER sec;
    USHORT i;

    nt = MoPeImageNtHeader(ImageBase);
    if (!nt) {
        return NULL;
    }

    sec = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (Rva >= sec->VirtualAddress &&
            Rva < sec->VirtualAddress + max(sec->Misc.VirtualSize, sec->SizeOfRawData)) {
            return (PVOID)(ImageBase + Rva);
        }
    }

    return (PVOID)(ImageBase + Rva);
}

_Use_decl_annotations_
PVOID
MoPeFindExportByName(ULONG_PTR ImageBase, PCCH ExportName)
{
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_EXPORT_DIRECTORY exp;
    PULONG names;
    PUSHORT ordinals;
    PULONG functions;
    ULONG i;
    ULONG expSize;

    nt = MoPeImageNtHeader(ImageBase);
    if (!nt) {
        return NULL;
    }

    if (nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress == 0) {
        return NULL;
    }

    expSize = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size;
    exp = (PIMAGE_EXPORT_DIRECTORY)MoPeRvaToVa(
        ImageBase,
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
    if (!exp || expSize < sizeof(IMAGE_EXPORT_DIRECTORY)) {
        return NULL;
    }

    names = (PULONG)MoPeRvaToVa(ImageBase, exp->AddressOfNames);
    ordinals = (PUSHORT)MoPeRvaToVa(ImageBase, exp->AddressOfNameOrdinals);
    functions = (PULONG)MoPeRvaToVa(ImageBase, exp->AddressOfFunctions);
    if (!names || !ordinals || !functions) {
        return NULL;
    }

    for (i = 0; i < exp->NumberOfNames; i++) {
        PCCH name = (PCCH)MoPeRvaToVa(ImageBase, names[i]);
        if (!name) {
            continue;
        }
        if (strcmp(name, ExportName) == 0) {
            ULONG rva = functions[ordinals[i]];
            if (rva >= nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress &&
                rva < (nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress + expSize)) {
                // Forwarder; ignoramos por enquanto.
                return NULL;
            }
            return MoPeRvaToVa(ImageBase, rva);
        }
    }

    return NULL;
}

_Use_decl_annotations_
NTSTATUS
MoPeGetSectionBounds(ULONG_PTR ImageBase, PCCH SectionName, PULONG_PTR SectionVa, PULONG SectionSize)
{
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_SECTION_HEADER sec;
    USHORT i;
    char name[IMAGE_SIZEOF_SHORT_NAME + 1];

    if (!SectionVa || !SectionSize) {
        return STATUS_INVALID_PARAMETER;
    }
    *SectionVa = 0;
    *SectionSize = 0;

    nt = MoPeImageNtHeader(ImageBase);
    if (!nt) {
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    sec = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        RtlZeroMemory(name, sizeof(name));
        RtlCopyMemory(name, sec->Name, IMAGE_SIZEOF_SHORT_NAME);
        if (_stricmp(name, SectionName) == 0) {
            *SectionVa = ImageBase + sec->VirtualAddress;
            *SectionSize = sec->Misc.VirtualSize;
            return STATUS_SUCCESS;
        }
    }

    return STATUS_NOT_FOUND;
}
