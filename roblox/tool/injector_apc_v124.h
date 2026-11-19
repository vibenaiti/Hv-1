// injector_apc_v124.h — v1.24: MANUAL PE MAPPING no alvo (sem LoadLibrary), IAT fixing pelo PEB do
// alvo, relocations aplicadas, e execucao do entrypoint (DllMain) por stub que preserva registradores
// e devolve o controle ao Rip original.
//
// Por que: o alvo rejeita imagem sem assinatura com ERROR_INVALID_IMAGE_HASH (577) medido no v1.23.
// Aqui nao existe loader envolvido: as secoes sao escritas pelo injetor e a IAT e' preenchida com
// enderecos resolvidos no PROPRIO alvo. Toda chamada de kernel sai de stub local (ssn do ntdll local).
#ifndef HV_INJECTOR_APC_V124_H
#define HV_INJECTOR_APC_V124_H

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef LONG(NTAPI* pV124Alloc)(HANDLE, PVOID*, ULONG_PTR, PSIZE_T, ULONG, ULONG);
typedef LONG(NTAPI* pV124Write)(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
typedef LONG(NTAPI* pV124Protect)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);
typedef LONG(NTAPI* pV124Free)(HANDLE, PVOID*, PSIZE_T, ULONG);

struct V124Sys {
    pV124Alloc   alloc;
    pV124Write   wr;
    pV124Protect prot;
    pV124Free    freemem;
    unsigned long ssn_alloc, ssn_write, ssn_protect, ssn_free;
    int ok;
};

static unsigned long v124_ssn(const char* name, int* ok) {
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    PVOID fn = nt ? (PVOID)GetProcAddress(nt, name) : NULL;
    unsigned long ssn = 0;
    int r = fn ? resolve_ssn(fn, &ssn) : 0;
    if (ok) *ok = r;
    return ssn;
}

static int v124_sys_init(V124Sys* s) {
    memset(s, 0, sizeof(*s));
    int a = 0, b = 0, c = 0, d = 0;
    s->ssn_alloc   = v124_ssn("NtAllocateVirtualMemory", &a);
    s->ssn_write   = v124_ssn("NtWriteVirtualMemory", &b);
    s->ssn_protect = v124_ssn("NtProtectVirtualMemory", &c);
    s->ssn_free    = v124_ssn("NtFreeVirtualMemory", &d);
    if (a) s->alloc   = (pV124Alloc)make_sys_stub(s->ssn_alloc);
    if (b) s->wr      = (pV124Write)make_sys_stub(s->ssn_write);
    if (c) s->prot    = (pV124Protect)make_sys_stub(s->ssn_protect);
    if (d) s->freemem = (pV124Free)make_sys_stub(s->ssn_free);
    s->ok = (s->alloc && s->wr && s->prot);
    printf("V124 SYSCALL NtAllocateVirtualMemory ssn=0x%lX NtWriteVirtualMemory ssn=0x%lX "
           "NtProtectVirtualMemory ssn=0x%lX NtFreeVirtualMemory ssn=0x%lX ok=%d\n",
           s->ssn_alloc, s->ssn_write, s->ssn_protect, s->ssn_free, s->ok);
    return s->ok;
}


// RVA -> offset DENTRO DO ARQUIVO em memoria. Sem isto, ler o diretorio de imports em img+rva
// estoura o buffer (foi um crash real: .rdata tem RVA 0x2000 e offset 0x200 num DLL de 3 KB).
static size_t v124_rva2off(PIMAGE_NT_HEADERS64 nt, unsigned int rva) {
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        unsigned int span = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + span)
            return (size_t)sec[i].PointerToRawData + (rva - sec[i].VirtualAddress);
    }
    return (size_t)rva;
}

struct V124Map {
    unsigned long long base, size, entry, delta;
    int sections, imports_dlls, imports_by_name, imports_by_ord, relocs, protect_ok;
    int delay_dlls, delay_fns, tls_n;
    unsigned long long tls_cb[8];
    char err[160];
};

// export por ORDINAL (necessario para imports sem nome)
static unsigned long long v124_export_ord(HANDLE hp, unsigned long long base, unsigned short ord) {
    unsigned char dos[0x40];
    if (!v123_read(hp, base, dos, sizeof(dos))) return 0;
    if (dos[0] != 'M' || dos[1] != 'Z') return 0;
    unsigned int lfanew = 0; memcpy(&lfanew, dos + 0x3C, 4);
    unsigned char nt[0x18 + 0x70 + 8];
    if (!v123_read(hp, base + lfanew, nt, sizeof(nt))) return 0;
    unsigned int exp_rva = 0;
    memcpy(&exp_rva, nt + 0x18 + 0x70, 4);
    if (!exp_rva) return 0;
    unsigned char dir[40];
    if (!v123_read(hp, base + exp_rva, dir, sizeof(dir))) return 0;
    unsigned int nfunc = 0, base_ord = 0, aof = 0;
    memcpy(&base_ord, dir + 0x10, 4);
    memcpy(&nfunc,    dir + 0x14, 4);
    memcpy(&aof,      dir + 0x1C, 4);
    if (!nfunc || !aof) return 0;
    if (ord < base_ord || ord - base_ord >= nfunc) return 0;
    unsigned int fn_rva = 0;
    if (!v123_read(hp, base + aof + (unsigned long long)(ord - base_ord) * 4, &fn_rva, 4)) return 0;
    if (!fn_rva) return 0;
    return base + fn_rva;
}

// ------------------------------------------------------------------------------------------
// MAP: le a imagem local e a replica no alvo (headers, secoes, relocs, IAT) — sem loader.
// ------------------------------------------------------------------------------------------
static int v124_map(HANDLE hp, const char* path, const V123Mod* mods, int nmods,
                    V124Sys* sys, V124Map* out, unsigned long long force_base) {
    memset(out, 0, sizeof(*out));
    FILE* f = fopen(path, "rb");
    if (!f) { snprintf(out->err, sizeof(out->err), "fopen falhou"); return 0; }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz < 0x200) { fclose(f); snprintf(out->err, sizeof(out->err), "arquivo pequeno"); return 0; }
    unsigned char* img = (unsigned char*)malloc((size_t)fsz);
    if (!img) { fclose(f); snprintf(out->err, sizeof(out->err), "OOM"); return 0; }
    size_t rd = fread(img, 1, (size_t)fsz, f);
    fclose(f);
    if (rd != (size_t)fsz) { free(img); snprintf(out->err, sizeof(out->err), "leitura parcial"); return 0; }

    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { free(img); snprintf(out->err, sizeof(out->err), "sem MZ"); return 0; }
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(img + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) { free(img); snprintf(out->err, sizeof(out->err), "sem PE"); return 0; }
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        free(img); snprintf(out->err, sizeof(out->err), "nao e' PE32+"); return 0;
    }
    const SIZE_T size_of_image = nt->OptionalHeader.SizeOfImage;
    const unsigned long long pref_base = nt->OptionalHeader.ImageBase;
    const unsigned int entry_rva = nt->OptionalHeader.AddressOfEntryPoint;
    const unsigned short nsec = nt->FileHeader.NumberOfSections;
    printf("V124 PE magic=PE32+ image_base=0x%llX size_of_image=0x%llX align_sec=0x%lX align_file=0x%lX "
           "entry_rva=0x%lX sections=%u\n",
           pref_base, (unsigned long long)size_of_image,
           (unsigned long)nt->OptionalHeader.SectionAlignment,
           (unsigned long)nt->OptionalHeader.FileAlignment, (unsigned long)entry_rva, nsec);

    // ---- 2. alocacao (PAGE_READWRITE) via syscall direto
    void* b = (void*)(uintptr_t)(force_base ? force_base : pref_base);
    SIZE_T rsz = size_of_image;
    LONG st = sys->alloc(hp, &b, 0, &rsz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (st < 0 || !b) {
        printf("V124 ALLOC base preferida 0x%llX recusada (NTSTATUS=0x%08lX), tentando livre\n",
               pref_base, (unsigned long)st);
        b = NULL; rsz = size_of_image;
        st = sys->alloc(hp, &b, 0, &rsz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    if (st < 0 || !b) { free(img); snprintf(out->err, sizeof(out->err), "NtAllocateVirtualMemory 0x%08lX", (unsigned long)st); return 0; }
    out->base = (unsigned long long)(uintptr_t)b;
    out->size = rsz;
    out->delta = out->base - pref_base;
    printf("V124 ALLOC base=0x%llX size=0x%llX (pedido 0x%llX) delta=0x%llX NTSTATUS=0x%08lX\n",
           out->base, (unsigned long long)rsz, pref_base, out->delta, (unsigned long)st);

    // ---- 3. copia headers + secoes (RW)
    SIZE_T wrote = 0;
    st = sys->wr(hp, (void*)(uintptr_t)out->base, img, nt->OptionalHeader.SizeOfHeaders, &wrote);
    if (st < 0) { free(img); snprintf(out->err, sizeof(out->err), "write headers 0x%08lX", (unsigned long)st); return 0; }
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned int i = 0; i < nsec; i++) {
        SIZE_T raw = sec[i].SizeOfRawData;
        if (!raw) continue;
        if ((size_t)sec[i].PointerToRawData + raw > (size_t)fsz) raw = (SIZE_T)((size_t)fsz - sec[i].PointerToRawData);
        st = sys->wr(hp, (void*)(uintptr_t)(out->base + sec[i].VirtualAddress),
                     img + sec[i].PointerToRawData, raw, &wrote);
        printf("V124 SECTION %-8.8s va=0x%lX raw=%lu ch=0x%lX write=%s(0x%08lX)\n",
               (char*)sec[i].Name, (unsigned long)sec[i].VirtualAddress, (unsigned long)raw,
               (unsigned long)sec[i].Characteristics, st >= 0 ? "ok" : "FAIL", (unsigned long)st);
        if (st < 0) { free(img); snprintf(out->err, sizeof(out->err), "write sec %u 0x%08lX", i, (unsigned long)st); return 0; }
        out->sections++;
    }

    // ---- relocations (obrigatorio quando delta != 0)
    if (out->delta) {
        const IMAGE_DATA_DIRECTORY* rd_ = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        if (!rd_->Size) {
            printf("V124 RELOC AVISO: imagem sem .reloc e base mudou -> enderecos absolutos ficam invalidos\n");
        } else {
            unsigned long long off = 0;
            int blocks = 0;
            while (off < rd_->Size) {
                IMAGE_BASE_RELOCATION* blk = (IMAGE_BASE_RELOCATION*)(img + v124_rva2off(nt, rd_->VirtualAddress) + off);
                if (!blk->SizeOfBlock) break;
                unsigned int nent = (blk->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
                WORD* ent = (WORD*)((unsigned char*)blk + sizeof(IMAGE_BASE_RELOCATION));
                for (unsigned int e = 0; e < nent; e++) {
                    unsigned int type = ent[e] >> 12;
                    unsigned int ofs  = ent[e] & 0xFFF;
                    unsigned long long patch_va = out->base + blk->VirtualAddress + ofs;
                    if (type == IMAGE_REL_BASED_DIR64) {
                        unsigned long long v = 0;
                        if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)patch_va, &v, 8, NULL)) continue;
                        v += out->delta;
                        sys->wr(hp, (void*)(uintptr_t)patch_va, &v, 8, &wrote);
                        printf("V124 RELOC rva=0x%lX target_va=0x%llX patch=0x%llX tipo=DIR64\n",
                               (unsigned long)(blk->VirtualAddress + ofs), patch_va, v);
                        out->relocs++;
                    } else if (type == IMAGE_REL_BASED_HIGHLOW) {
                        unsigned int v = 0;
                        if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)patch_va, &v, 4, NULL)) continue;
                        v = (unsigned int)(v + (unsigned int)out->delta);
                        sys->wr(hp, (void*)(uintptr_t)patch_va, &v, 4, &wrote);
                        out->relocs++;
                    }
                }
                off += blk->SizeOfBlock;
                blocks++;
            }
            printf("V124 RELOC blocos=%d patches=%d\n", blocks, out->relocs);
        }
    }

    // ---- 4. IAT: resolve cada import no PEB do ALVO (nada de LoadLibrary)
    const IMAGE_DATA_DIRECTORY* idir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (idir->Size) {
        IMAGE_IMPORT_DESCRIPTOR* imp = (IMAGE_IMPORT_DESCRIPTOR*)(img + v124_rva2off(nt, idir->VirtualAddress));
        for (; imp->Name; imp++) {
            const char* dll = (const char*)img + v124_rva2off(nt, imp->Name);
            unsigned long long dbase = 0;
            for (int i = 0; i < nmods; i++) if (!_stricmp(mods[i].name, dll)) { dbase = mods[i].base; break; }
            if (!dbase) { printf("V124 IMPORT %s: base AUSENTE no PEB do alvo -> falha dura\n", dll); free(img); snprintf(out->err, sizeof(out->err), "modulo ausente: %s", dll); return 0; }
            unsigned long long oft = imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk;
            IMAGE_THUNK_DATA64* thunk = (IMAGE_THUNK_DATA64*)(img + v124_rva2off(nt, (unsigned int)oft));
            unsigned long long ft_va = out->base + imp->FirstThunk;
            int k = 0;
            for (; thunk->u1.AddressOfData; thunk++, k++) {
                unsigned long long fn = 0;
                if (thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64) {
                    unsigned short ord = (unsigned short)(thunk->u1.Ordinal & 0xFFFF);
                    fn = v124_export_ord(hp, dbase, ord);
                    if (fn) out->imports_by_ord++;
                    else printf("V124 IMPORT %s ord=%u NAO resolvido\n", dll, ord);
                } else {
                    IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(img + v124_rva2off(nt, (unsigned int)thunk->u1.AddressOfData));
                    char fwd[128];
                    fn = v123_export(hp, dbase, (const char*)ibn->Name, fwd, sizeof(fwd));
                    if (fn) out->imports_by_name++;
                    else printf("V124 IMPORT %s!%s NAO resolvido%s%s\n", dll, (const char*)ibn->Name,
                                fwd[0] ? " forwarder=" : "", fwd[0] ? fwd : "");
                }
                if (!fn) { free(img); snprintf(out->err, sizeof(out->err), "import nao resolvido %s", dll); return 0; }
                st = sys->wr(hp, (void*)(uintptr_t)(ft_va + (unsigned long long)k * 8), &fn, 8, &wrote);
                if (st < 0) { free(img); snprintf(out->err, sizeof(out->err), "write IAT 0x%08lX", (unsigned long)st); return 0; }
                if (k == 0) out->imports_dlls++;
            }
            printf("V124 IMPORT %-16s base=0x%llX funcoes=%d\n", dll, dbase, k);
        }
    }


    // ---- 4b. DELAY-LOAD imports (IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT = 13)
    {
        const IMAGE_DATA_DIRECTORY* dd = &nt->OptionalHeader.DataDirectory[13];
        if (dd->Size) {
            IMAGE_DELAYLOAD_DESCRIPTOR* dl = (IMAGE_DELAYLOAD_DESCRIPTOR*)(img + v124_rva2off(nt, dd->VirtualAddress));
            for (; dl->DllNameRVA; dl++) {
                int use_rva = dl->Attributes.RvaBased ? 1 : 0;
                unsigned int name_rva = use_rva ? dl->DllNameRVA : (unsigned int)(dl->DllNameRVA - (unsigned int)pref_base);
                const char* dlln = (const char*)img + v124_rva2off(nt, name_rva);
                unsigned long long dbase = 0;
                for (int i = 0; i < nmods; i++) if (!_stricmp(mods[i].name, dlln)) { dbase = mods[i].base; break; }
                if (!dbase) { printf("V124 DELAY %s base ausente -> falha dura\n", dlln); free(img); snprintf(out->err, sizeof(out->err), "delay modulo ausente: %s", dlln); return 0; }
                unsigned int int_rva = use_rva ? dl->ImportNameTableRVA : (unsigned int)(dl->ImportNameTableRVA - (unsigned int)pref_base);
                unsigned int iat_rva = use_rva ? dl->ImportAddressTableRVA : (unsigned int)(dl->ImportAddressTableRVA - (unsigned int)pref_base);
                IMAGE_THUNK_DATA64* th = (IMAGE_THUNK_DATA64*)(img + v124_rva2off(nt, int_rva));
                unsigned long long iat_va = out->base + iat_rva;
                int k = 0;
                for (; th->u1.AddressOfData; th++, k++) {
                    unsigned long long fn = 0;
                    if (th->u1.Ordinal & IMAGE_ORDINAL_FLAG64) {
                        fn = v124_export_ord(hp, dbase, (unsigned short)(th->u1.Ordinal & 0xFFFF));
                    } else {
                        IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(img + v124_rva2off(nt, (unsigned int)th->u1.AddressOfData));
                        char fwd[128];
                        fn = v123_export(hp, dbase, (const char*)ibn->Name, fwd, sizeof(fwd));
                    }
                    if (!fn) { printf("V124 DELAY %s thunk %d NAO resolvido\n", dlln, k); free(img); snprintf(out->err, sizeof(out->err), "delay import nao resolvido"); return 0; }
                    sys->wr(hp, (void*)(uintptr_t)(iat_va + (unsigned long long)k * 8), &fn, 8, &wrote);
                }
                printf("V124 DELAY %-16s base=0x%llX funcoes=%d (rva_based=%d)\n", dlln, dbase, k, use_rva);
                out->delay_dlls++; out->delay_fns += k;
            }
        }
    }

    // ---- 4c. TLS CALLBACKS (IMAGE_DIRECTORY_ENTRY_TLS = 9): lidos do alvo JA' com relocs aplicadas
    {
        const IMAGE_DATA_DIRECTORY* td = &nt->OptionalHeader.DataDirectory[9];
        if (td->Size) {
            unsigned long long tls_struct = out->base + td->VirtualAddress;
            unsigned long long cbs = 0;
            if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(tls_struct + 0x18), &cbs, 8, NULL) && cbs) {
                for (int i = 0; i < 8; i++) {
                    unsigned long long cb = 0;
                    if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(cbs + (unsigned long long)i * 8), &cb, 8, NULL)) break;
                    if (!cb) break;
                    out->tls_cb[out->tls_n++] = cb;
                }
            }
            printf("V124 TLS dir_rva=0x%lX callbacks=%d%s\n", (unsigned long)td->VirtualAddress, out->tls_n,
                   out->tls_n ? "" : " (nenhum callback)");
            for (int i = 0; i < out->tls_n; i++) printf("V124 TLS cb[%d]=0x%llX\n", i, out->tls_cb[i]);
        }
    }

    // ---- 5. protecoes por secao
    for (unsigned int i = 0; i < nsec; i++) {
        if (!sec[i].SizeOfRawData) continue;
        unsigned long long va = out->base + sec[i].VirtualAddress;
        void* pv = (void*)(uintptr_t)va;
        SIZE_T psz = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (psz > sec[i].SizeOfRawData) psz = sec[i].SizeOfRawData;
        unsigned long newp = PAGE_READWRITE;
        if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) newp = PAGE_EXECUTE_READWRITE;   // pedido da spec
        else if (!(sec[i].Characteristics & IMAGE_SCN_MEM_WRITE)) newp = PAGE_READONLY;
        unsigned long old = 0;
        LONG ps = sys->prot(hp, &pv, &psz, newp, &old);
        printf("V124 PROTECT %-8.8s va=0x%llX size=0x%llX new=0x%lX old=0x%lX NTSTATUS=0x%08lX\n",
               (char*)sec[i].Name, va, (unsigned long long)psz, newp, old, (unsigned long)ps);
        if (ps >= 0) out->protect_ok++;
    }

    out->entry = out->base + entry_rva;
    printf("V124 MAP dll=%s base=0x%llX entry=0x%llX secoes=%d relocs=%d imports=%d (nome=%d ord=%d)\n",
           path, out->base, out->entry, out->sections, out->relocs,
           out->imports_by_name + out->imports_by_ord, out->imports_by_name, out->imports_by_ord);
    free(img);
    return 1;
}

// ------------------------------------------------------------------------------------------
// STUB de chamada do DllMain: hinst/dwReason/lpReserved nos registradores certos, pilha alinhada,
// e retorno ao Rip original. Opcionalmente sinaliza um Event ao final (prova de execucao).
// ------------------------------------------------------------------------------------------
static int v124_dllmain_stub(HANDLE hp, unsigned long long entry, unsigned long long hinst,
                             unsigned long long evt_handle, unsigned long ssn_setevent,
                             unsigned long long orig_rip, unsigned long long* stub_out, int* size_out) {
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V124 EXEC_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long base = (unsigned long long)(uintptr_t)block;
    unsigned long long thunk = base + 0x100;
    unsigned long long code = base + 0x200;

    unsigned char t[16]; int ti = 0;
    t[ti++] = 0x4C; t[ti++] = 0x8B; t[ti++] = 0xD1;
    t[ti++] = 0xB8; memcpy(t + ti, &ssn_setevent, 4); ti += 4;
    t[ti++] = 0x0F; t[ti++] = 0x05;
    t[ti++] = 0xC3;

    unsigned char c[128]; int k = 0;
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;                     // push rax,rcx,rdx
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;      // push r8,r9
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x28;      // sub rsp,0x28
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &hinst, 8); k += 8;  // mov rcx, hinst
    c[k++] = 0xBA; { unsigned int one = 1; memcpy(c + k, &one, 4); } k += 4;   // mov edx, DLL_PROCESS_ATTACH
    c[k++] = 0x45; c[k++] = 0x31; c[k++] = 0xC0;                     // xor r8, r8
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &entry, 8); k += 8;  // mov rax, entry
    c[k++] = 0xFF; c[k++] = 0xD0;                                    // call rax
    if (evt_handle && ssn_setevent) {
        c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &evt_handle, 8); k += 8;
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &thunk, 8); k += 8;
        c[k++] = 0xFF; c[k++] = 0xD0;
    }
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x28;      // add rsp,0x28
    c[k++] = 0x41; c[k++] = 0x59; c[k++] = 0x41; c[k++] = 0x58;      // pop r9,r8
    c[k++] = 0x5A; c[k++] = 0x59; c[k++] = 0x58;                     // pop rdx,rcx,rax
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xE0;                                    // jmp orig_rip

    if (!WriteProcessMemory(hp, (void*)(uintptr_t)thunk, t, ti, NULL) ||
        !WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) {
        printf("V124 EXEC_FAIL: WriteProcessMemory err=%lu\n", GetLastError());
        VirtualFreeEx(hp, block, 0, MEM_RELEASE);
        return 0;
    }
    printf("V124 EXEC_STUB code=0x%llX (%d B) entry=0x%llX hinst=0x%llX orig_rip=0x%llX\n",
           code, k, entry, hinst, orig_rip);
    *stub_out = code;
    if (size_out) *size_out = k;
    return 1;
}

// ------------------------------------------------------------------------------------------
// B) Heuristica por VTABLE: ponteiro de stack que cai em .rdata do d3d11/dxgi (vtable) ou em .text
//    (thunk de metodo). Mede-se o que EXISTE: contagem por faixa de secao, nao export.
// ------------------------------------------------------------------------------------------
struct V124Vt {
    unsigned long long d3d11_base, d3d11_text_lo, d3d11_text_hi, d3d11_rdata_lo, d3d11_rdata_hi;
    unsigned long long dxgi_base,  dxgi_text_lo,  dxgi_text_hi,  dxgi_rdata_lo,  dxgi_rdata_hi;
    int ok;
};

static int v124_vt_init(HANDLE hp, const V123Mod* mods, int nmods, V124Vt* v) {
    memset(v, 0, sizeof(*v));
    struct { const char* name; unsigned long long* base; unsigned long long* tl; unsigned long long* th;
             unsigned long long* rl; unsigned long long* rh; } tab[] = {
        { "d3d11.dll", &v->d3d11_base, &v->d3d11_text_lo, &v->d3d11_text_hi, &v->d3d11_rdata_lo, &v->d3d11_rdata_hi },
        { "dxgi.dll",  &v->dxgi_base,  &v->dxgi_text_lo,  &v->dxgi_text_hi,  &v->dxgi_rdata_lo,  &v->dxgi_rdata_hi },
    };
    for (int m = 0; m < 2; m++) {
        for (int i = 0; i < nmods; i++) {
            if (_stricmp(mods[i].name, tab[m].name)) continue;
            unsigned long long base = mods[i].base;
            *tab[m].base = base;
            // cabecalhos no alvo -> secoes .text/.rdata
            unsigned char dos[0x40];
            if (!v123_read(hp, base, dos, sizeof(dos)) || dos[0] != 'M') break;
            unsigned int lfanew = 0; memcpy(&lfanew, dos + 0x3C, 4);
            unsigned char nt[0x18 + 0x70 + 8];
            if (!v123_read(hp, base + lfanew, nt, sizeof(nt))) break;
            unsigned short nsec = 0; memcpy(&nsec, nt + 0x06, 2);                // FileHeader.NumberOfSections (nt+4+2)
            unsigned short optsz = 0; memcpy(&optsz, nt + 0x14, 2);              // FileHeader.SizeOfOptionalHeader (nt+4+16)
            unsigned long long sh = base + lfanew + 0x18 + optsz;
            for (int s = 0; s < nsec && s < 96; s++) {
                unsigned char h[40];
                if (!v123_read(hp, sh + (unsigned long long)s * 40, h, 40)) break;
                char nm[9]; memset(nm, 0, 9); memcpy(nm, h, 8);
                unsigned int vsz = 0, va = 0; memcpy(&vsz, h + 8, 4); memcpy(&va, h + 12, 4);
                unsigned long long lo = base + va, hi = lo + (vsz ? vsz : 0x1000);
                if (!_strnicmp(nm, ".text", 5)) { *tab[m].tl = lo; *tab[m].th = hi; }
                if (!_strnicmp(nm, ".rdata", 6)) { *tab[m].rl = lo; *tab[m].rh = hi; }
            }
            printf("V124 VT %s base=0x%llX text=[0x%llX,0x%llX) rdata=[0x%llX,0x%llX)\n",
                   tab[m].name, base, *tab[m].tl, *tab[m].th, *tab[m].rl, *tab[m].rh);
            break;
        }
    }
    v->ok = (v->d3d11_base || v->dxgi_base);
    return v->ok;
}

// score de vtable: qword da stack dentro do .rdata (vtable) = 10; dentro do .text = 8
static int v124_vt_score(HANDLE hp, DWORD tid, const V124Vt* v, unsigned long long* rip_out,
                         char* sigs, size_t sigsz) {
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) return -1;
    if (SuspendThread(ht) == (DWORD)-1) { CloseHandle(ht); return -1; }
    CONTEXT cx; memset(&cx, 0, sizeof(cx)); cx.ContextFlags = CONTEXT_CONTROL;
    int score = 0; sigs[0] = 0;
    if (GetThreadContext(ht, &cx)) {
        unsigned long long rsp = (unsigned long long)cx.Rsp;
        if (rip_out) *rip_out = (unsigned long long)cx.Rip;
        unsigned char st[2048]; SIZE_T got = 0;
        for (int ck = 0; rsp && ck < 4; ck++) {
            SIZE_T g2 = 0;
            if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(rsp + (unsigned long long)ck * 512), st + ck * 512, 512, &g2)) {
                got += g2;
                if (g2 < 512) break;
            } else break;
        }
        for (SIZE_T i = 0; i + 8 <= got; i += 8) {
            unsigned long long q = 0; memcpy(&q, st + i, 8);
            if (!q) continue;
            if ((v->d3d11_rdata_lo && q >= v->d3d11_rdata_lo && q < v->d3d11_rdata_hi) ||
                (v->dxgi_rdata_lo  && q >= v->dxgi_rdata_lo  && q < v->dxgi_rdata_hi)) {
                if (score < 10) score = 10;
                strncat_s(sigs, sigsz, "VTABLE-rdata!10,", _TRUNCATE);
            } else if ((v->d3d11_text_lo && q >= v->d3d11_text_lo && q < v->d3d11_text_hi) ||
                       (v->dxgi_text_lo  && q >= v->dxgi_text_lo  && q < v->dxgi_text_hi)) {
                if (score < 8) score = 8;
                strncat_s(sigs, sigsz, "VTCODE-text!8,", _TRUNCATE);
            }
        }
    }
    ResumeThread(ht);
    CloseHandle(ht);
    return score;
}


// ------------------------------------------------------------------------------------------
// v1.25) HOOK-AWARE: censo dos stubs de syscall NO ALVO + stub local + validacao da SSN.
// MEDIDO no cliente (v1.24/v1.25): 8 de 17 stubs da ntdll estao com E9 (jmp rel32) para um trampolim
// privado. O numero de syscall continua valido (o hook troca o INICIO da funcao, nao a tabela), e o
// injetor nunca chama a ntdll do alvo: usa stub local (mov r10,rcx; mov eax,ssn; syscall; ret).
// O detector existe para PROVAR isso no log, funcao por funcao.
// ------------------------------------------------------------------------------------------
struct V125Hook {
    const char* fn;
    unsigned long ssn;
    int hooked;          // 0 limpo, 1 E9, 2 FF25, 3 outro
    unsigned long long dst;
    unsigned char first[8];
};

static int v125_hook_one(HANDLE hp, unsigned long long nt_base, const char* fn, unsigned long ssn,
                         V125Hook* out) {
    memset(out, 0, sizeof(*out));
    out->fn = fn; out->ssn = ssn;
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    unsigned char* own = nt ? (unsigned char*)GetProcAddress(nt, fn) : NULL;
    if (!own || !nt_base) return 0;
    unsigned long long rva = (unsigned long long)(uintptr_t)own - (unsigned long long)(uintptr_t)nt;
    unsigned long long tva = nt_base + rva;
    SIZE_T got = 0;
    if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)tva, out->first, 8, &got) || got != 8) return 0;
    if (out->first[0] == 0xE9) {
        int rel = 0; memcpy(&rel, out->first + 1, 4);
        out->hooked = 1;
        out->dst = tva + 5 + (long long)rel;
    } else if (out->first[0] == 0xFF && out->first[1] == 0x25) {
        int rel = 0; memcpy(&rel, out->first + 2, 4);
        unsigned long long slot = tva + 6 + (long long)rel;
        unsigned long long v = 0;
        ReadProcessMemory(hp, (LPCVOID)(uintptr_t)slot, &v, 8, NULL);
        out->hooked = 2;
        out->dst = v;
    } else {
        out->hooked = (out->first[0] == 0x4C && out->first[1] == 0x8B) ? 0 : 3;
    }
    return 1;
}

// valida a SSN pelo CAMINHO COMPLETO: chama o stub local de NtSetEvent e confere o EFEITO no objeto
// (o evento fica sinalizado). NtQuerySystemTime NAO serve de referencia: medido que ele esta' hookado
// em TODOS os processos desta maquina (inclusive notepad.exe), logo nao existe stub "limpo" para
// comparar. KUSER_SHARED_DATA+0x300 tambem nao tem tabela de SSN: guarda o stub de transicao.
static int v125_ssn_validate(HANDLE hp_unused) {
    (void)hp_unused;
    unsigned long ssn = 0;
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    PVOID fn = nt ? (PVOID)GetProcAddress(nt, "NtSetEvent") : NULL;
    if (!fn || !resolve_ssn(fn, &ssn)) return 0;
    typedef LONG(NTAPI* pSetEv)(HANDLE, long*);
    pSetEv f = (pSetEv)make_sys_stub(ssn);
    HANDLE ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    long prev = 0;
    LONG st = ev ? f(ev, &prev) : -1;
    DWORD w = ev ? WaitForSingleObject(ev, 1000) : 0xFFFFFFFF;
    int sig = (w == WAIT_OBJECT_0) ? 1 : 0;
    unsigned long long ksd = 0;
    memcpy(&ksd, (const void*)0x7FFE0300ULL, 8);
    printf("V125 SSN_CHECK NtSetEvent ssn=0x%lX stub_nts=0x%08lX evento_sinalizado=%d ok=%d\n",
           ssn, (unsigned long)st, sig, (st == 0 && sig) ? 1 : 0);
    printf("V125 SSN_CHECK KUSER_SHARED_DATA+0x300=0x%llX (TickCountMultiplier medido; NAO ha tabela de SSN aqui)\n", ksd);
    if (ev) CloseHandle(ev);
    return (st == 0 && sig) ? 1 : 0;
}

// v1.25: entry stub COM TLS callbacks antes do DllMain (ordem do loader: TLS -> DllMain).
static int v125_entry_stub(HANDLE hp, unsigned long long entry, unsigned long long hinst,
                           const unsigned long long* tls, int tls_n,
                           unsigned long long evt_handle, unsigned long ssn_setevent,
                           unsigned long long orig_rip, unsigned long long* stub_out, int* size_out) {
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V125 EXEC_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long base = (unsigned long long)(uintptr_t)block;
    unsigned long long thunk = base + 0x100;
    unsigned long long code = base + 0x200;
    unsigned char t[16]; int ti = 0;
    t[ti++] = 0x4C; t[ti++] = 0x8B; t[ti++] = 0xD1;
    t[ti++] = 0xB8; memcpy(t + ti, &ssn_setevent, 4); ti += 4;
    t[ti++] = 0x0F; t[ti++] = 0x05;
    t[ti++] = 0xC3;
    unsigned char c[256]; int k = 0;
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x28;
    for (int i = 0; i < tls_n && i < 8; i++) {
        unsigned long long cb = tls[i];
        c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &hinst, 8); k += 8;
        c[k++] = 0xBA; { unsigned int one = 1; memcpy(c + k, &one, 4); } k += 4;
        c[k++] = 0x45; c[k++] = 0x31; c[k++] = 0xC0;
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &cb, 8); k += 8;
        c[k++] = 0xFF; c[k++] = 0xD0;
    }
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &hinst, 8); k += 8;
    c[k++] = 0xBA; { unsigned int one = 1; memcpy(c + k, &one, 4); } k += 4;
    c[k++] = 0x45; c[k++] = 0x31; c[k++] = 0xC0;
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &entry, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xD0;
    if (evt_handle && ssn_setevent) {
        c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &evt_handle, 8); k += 8;
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &thunk, 8); k += 8;
        c[k++] = 0xFF; c[k++] = 0xD0;
    }
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x28;
    c[k++] = 0x41; c[k++] = 0x59; c[k++] = 0x41; c[k++] = 0x58;
    c[k++] = 0x5A; c[k++] = 0x59; c[k++] = 0x58;
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xE0;
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)thunk, t, ti, NULL) ||
        !WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) {
        printf("V125 EXEC_FAIL: WriteProcessMemory err=%lu\n", GetLastError());
        VirtualFreeEx(hp, block, 0, MEM_RELEASE);
        return 0;
    }
    printf("V125 EXEC_STUB code=0x%llX (%d B) tls=%d entry=0x%llX orig_rip=0x%llX\n",
           code, k, tls_n, entry, orig_rip);
    *stub_out = code;
    if (size_out) *size_out = k;
    return 1;
}

#endif
