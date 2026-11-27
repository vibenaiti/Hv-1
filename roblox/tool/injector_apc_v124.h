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

// v1.26: resolver com FORWARDER. Export que aponta para dentro do proprio diretorio de export e' um
// encaminhamento ("NTDLL.NtdllDefWindowProc_A"): resolve no modulo nomeado, dentro do alvo.
// Medido: USER32!DefWindowProcA da hv1_native.dll e' forwarder — sem isto a IAT nao fecha.
static unsigned long long v126_export_fwd(HANDLE hp, const V123Mod* mods, int nmods,
                                          unsigned long long base, const char* name, int depth) {
    char fwd[128];
    unsigned long long va = v123_export(hp, base, name, fwd, sizeof(fwd));
    if (va) return va;
    if (depth > 2) return 0;
    // v1.27e: o scan por TODOS os modulos vale tambem quando NAO ha forwarder (export ausente no
    // modulo nomeado): medido com WINHTTP.dll!WinHttpQueryHeaders, que retornava antes do scan.
    if (!fwd[0]) {
        for (int m = 0; m < nmods; m++) {
            if (!mods[m].base || mods[m].base == base) continue;
            unsigned long long r = v126_export_fwd(hp, mods, nmods, mods[m].base, name, depth + 1);
            if (r) { printf("V126 EXPORT_ANY %s -> %s!%s resolvido=0x%llX\n", name, mods[m].name, name, r); return r; }
        }
        return 0;
    }
    char mod[96]; memset(mod, 0, sizeof(mod));
    int i = 0;
    while (fwd[i] && fwd[i] != '.' && i < 95) { mod[i] = fwd[i]; i++; }
    if (fwd[i] != '.') return 0;
    const char* fn = fwd + i + 1;
    for (int m = 0; m < nmods; m++) {
        if (_stricmp(mods[m].name, mod)) {
            // aceita tambem "mod.dll" contra nome sem sufixo
            char a[96], b[96]; strncpy_s(a, sizeof(a), mods[m].name, _TRUNCATE); strncpy_s(b, sizeof(b), mod, _TRUNCATE);
            char* d1 = strstr(a, ".dll"); if (d1) *d1 = 0;
            char* d2 = strstr(b, ".dll"); if (d2) *d2 = 0;
            if (_stricmp(a, b)) continue;
        }
        unsigned long long r = v126_export_fwd(hp, mods, nmods, mods[m].base, fn, depth + 1);
        printf("V126 FWD %s -> %s!%s resolvido=0x%llX\n", name, mods[m].name, fn, r);
        return r;
    }
    // API SETS (api-ms-win-*, ext-ms-win-*) nao aparecem no PEB: sao virtuais. Medido com
    // KERNEL32!SleepConditionVariableSRW -> api-ms-win-core-synch-l1-2-0!... A resolucao cai para os
    // modulos de implementacao presentes no alvo, do mais core para o menos.
    if (!_strnicmp(mod, "api-ms-", 7) || !_strnicmp(mod, "ext-ms-", 7) || !_strnicmp(mod, "api-", 4)) {
        const char* fallback[] = { "KERNELBASE.dll", "kernel32.dll", "ntdll.dll", "combase.dll",
                                   "advapi32.dll", "user32.dll", "gdi32.dll", "ole32.dll",
                                   "shell32.dll", "ws2_32.dll", "winhttp.dll", "bcrypt.dll", NULL };
        for (int c = 0; fallback[c]; c++) {
            for (int m = 0; m < nmods; m++) {
                if (_stricmp(mods[m].name, fallback[c])) continue;
                unsigned long long r = v126_export_fwd(hp, mods, nmods, mods[m].base, fn, depth + 1);
                if (r) { printf("V126 APISET %s -> %s!%s resolvido=0x%llX\n", name, mods[m].name, fn, r); return r; }
            }
        }
    }
    // v1.27e: ultimo recurso para API SETS/forwarders — varrer os modulos REALMENTE carregados no alvo,
    // em ordem, e usar o primeiro que exporta o nome. A lista fixa acima nao cobre todo forwarder
    // (medido: `import nao resolvido WINHTTP.dll` com o modulo presente, porque o alvo era outro).
    for (int m = 0; m < nmods; m++) {
        if (!mods[m].base || mods[m].base == base) continue;
        if (_stricmp(mods[m].name, "ntdll.dll") == 0) continue;   // ntdll e' o ultimo caso, abaixo
        unsigned long long r = v126_export_fwd(hp, mods, nmods, mods[m].base, fn, depth + 1);
        if (r) { printf("V126 APISET_ANY %s -> %s!%s resolvido=0x%llX\n", name, mods[m].name, fn, r); return r; }
    }
    printf("V126 FWD %s -> %s!%s: modulo do forwarder ausente no alvo\n", name, mod, fn);
    return 0;
}

// ------------------------------------------------------------------------------------------
// MAP: le a imagem local e a replica no alvo (headers, secoes, relocs, IAT) — sem loader.
// ------------------------------------------------------------------------------------------
static int v124_map(HANDLE hp, const char* path, const V123Mod* mods, int nmods,
                    V124Sys* sys, V124Map* out, unsigned long long force_base) {
    memset(out, 0, sizeof(*out));
    // toda falha sai com base/entry zerados: o chamador nao pode executar uma imagem meia-mapeada
    #define V124_ERR(...) do { out->base = 0; out->entry = 0; snprintf(out->err, sizeof(out->err), __VA_ARGS__); free(img); return 0; } while (0)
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
    if (rd != (size_t)fsz) { V124_ERR("leitura parcial"); }

    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { V124_ERR("sem MZ"); }
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(img + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) { V124_ERR("sem PE"); }
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        V124_ERR("nao e PE32+");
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
    if (st < 0 || !b) { V124_ERR("NtAllocateVirtualMemory 0x%08lX", (unsigned long)st); }
    out->base = (unsigned long long)(uintptr_t)b;
    out->size = rsz;
    out->delta = out->base - pref_base;
    printf("V124 ALLOC base=0x%llX size=0x%llX (pedido 0x%llX) delta=0x%llX NTSTATUS=0x%08lX\n",
           out->base, (unsigned long long)rsz, pref_base, out->delta, (unsigned long)st);

    // ---- 3. copia headers + secoes (RW)
    SIZE_T wrote = 0;
    st = sys->wr(hp, (void*)(uintptr_t)out->base, img, nt->OptionalHeader.SizeOfHeaders, &wrote);
    if (st < 0) { V124_ERR("write headers 0x%08lX", (unsigned long)st); }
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
        if (st < 0) { V124_ERR("write sec %u 0x%08lX", i, (unsigned long)st); }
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
            if (!dbase) { printf("V124 IMPORT %s: base AUSENTE no PEB do alvo -> falha dura\n", dll); V124_ERR("modulo ausente: %s", dll); }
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
                    fn = v126_export_fwd(hp, mods, nmods, dbase, (const char*)ibn->Name, 0);
                    if (fn) out->imports_by_name++;
                    else printf("V124 IMPORT %s!%s NAO resolvido%s%s\n", dll, (const char*)ibn->Name,
                                fwd[0] ? " forwarder=" : "", fwd[0] ? fwd : "");
                }
                if (!fn) { V124_ERR("import nao resolvido %s", dll); }
                st = sys->wr(hp, (void*)(uintptr_t)(ft_va + (unsigned long long)k * 8), &fn, 8, &wrote);
                if (st < 0) { V124_ERR("write IAT 0x%08lX", (unsigned long)st); }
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
                if (!dbase) { printf("V124 DELAY %s base ausente -> falha dura\n", dlln); V124_ERR("delay modulo ausente: %s", dlln); }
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
                        fn = v126_export_fwd(hp, mods, nmods, dbase, (const char*)ibn->Name, 0);
                    }
                    if (!fn) { printf("V124 DELAY %s thunk %d NAO resolvido\n", dlln, k); V124_ERR("delay import nao resolvido"); }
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
    unsigned long long ret_slot = base + 0x300;
    unsigned long long mark_slot = base + 0x310;  // v1.26c: progresso do call do DllMain (1=entrou, 2=voltou)

    unsigned char t[16]; int ti = 0;
    t[ti++] = 0x4C; t[ti++] = 0x8B; t[ti++] = 0xD1;
    t[ti++] = 0xB8; memcpy(t + ti, &ssn_setevent, 4); ti += 4;
    t[ti++] = 0x0F; t[ti++] = 0x05;
    t[ti++] = 0xC3;

    unsigned char c[256]; int k = 0;   // v1.26c: era c[128] e o stub passou a medir 136 B apos a
                                        // telemetria (ret + marcador) -> estouro de piso local e
                                        // crash do injetor logo apos imprimir EXEC_STUB
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;                     // push rax,rcx,rdx
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;      // push r8,r9
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x20;   // v1.27c: 5 pushes deixam rsp%16==0; o callee precisa ver 8 -> 0x20 (0x28 desalinhava e o movaps do loader tomava AV)      // sub rsp,0x28
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &hinst, 8); k += 8;  // mov rcx, hinst
    c[k++] = 0xBA; { unsigned int one = 1; memcpy(c + k, &one, 4); } k += 4;   // mov edx, DLL_PROCESS_ATTACH
    c[k++] = 0x45; c[k++] = 0x31; c[k++] = 0xC0;                     // xor r8, r8
    {   // v1.26c: marca 1 = vai entrar no call do DllMain
        unsigned long long one = 1;
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &one, 8); k += 8;
        c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &mark_slot, 8); k += 8;
    }
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &entry, 8); k += 8;  // mov rax, entry
    c[k++] = 0xFF; c[k++] = 0xD0;                                    // call rax
    // v1.26: captura do RETORNO do DllMain (distingue "nao retornou" de "retornou FALSE")
    c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &ret_slot, 8); k += 8;
    {   // v1.26c: marca 1 = entrou no call | 2 = voltou do call
        unsigned long long two = 2;
        // (marca ANTES do call ja' foi emitida abaixo, entao aqui so' o 2)
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &two, 8); k += 8;
        c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &mark_slot, 8); k += 8;
    }
    if (evt_handle && ssn_setevent) {
        c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &evt_handle, 8); k += 8;
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &thunk, 8); k += 8;
        c[k++] = 0xFF; c[k++] = 0xD0;
    }
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x20;   // v1.27c: par do sub acima      // add rsp,0x28
    c[k++] = 0x41; c[k++] = 0x59; c[k++] = 0x41; c[k++] = 0x58;      // pop r9,r8
    c[k++] = 0x5A; c[k++] = 0x59; c[k++] = 0x58;                     // pop rdx,rcx,rax
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xE0;                                    // jmp orig_rip

    if (k > (int)sizeof(c)) { printf("V127 EXEC_FAIL: stub %d B > buffer %d\n", k, (int)sizeof(c)); return 0; }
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
    unsigned long long ret_slot = base + 0x300;   // v1.26b: valor de retorno do DllMain
    unsigned long long mark_slot = base + 0x310;  // v1.26c: progresso (1=entrou no call, 2=retornou)
    unsigned char t[16]; int ti = 0;
    t[ti++] = 0x4C; t[ti++] = 0x8B; t[ti++] = 0xD1;
    t[ti++] = 0xB8; memcpy(t + ti, &ssn_setevent, 4); ti += 4;
    t[ti++] = 0x0F; t[ti++] = 0x05;
    t[ti++] = 0xC3;
    unsigned char c[256]; int k = 0;
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x20;   // v1.27c: 5 pushes deixam rsp%16==0; o callee precisa ver 8 -> 0x20 (0x28 desalinhava e o movaps do loader tomava AV)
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
    c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &ret_slot, 8); k += 8;
    if (evt_handle && ssn_setevent) {
        c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &evt_handle, 8); k += 8;
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &thunk, 8); k += 8;
        c[k++] = 0xFF; c[k++] = 0xD0;
    }
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x20;   // v1.27c: par do sub acima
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

// ============================================================================
// v1.26) CENSO DIRETIVO (--dump-deps) + REGISTRO SINTETICO NO PEB
// ============================================================================
// Lê a DLL localmente e DEVOLVE AS DECISOES do mapper: precisa executar TLS? precisa entrar no
// PEB (auto-descoberta por nome)? tem CRT estatico? tem delay-imports? quantas entradas SEH?
// Nada de advinhar: o log e' a configuracao.

// ------------------------------------------------------------------------------------------
// v1.26) TLS: o loader aloca um INDICE de TLS para a imagem e escreve em AddressOfIndex; o CRT
// ESTATICO (hv1_native.dll e' /MT, medido) usa esse indice (_tls_index) em __declspec(thread).
// Sem ele o init estatico le lixo. Aqui: chama kernel32!TlsAlloc DENTRO do alvo e grava o indice.
// ------------------------------------------------------------------------------------------
static unsigned long long v126_tls_idx_va(HANDLE hp, unsigned long long base, unsigned int tls_rva) {
    if (!tls_rva) return 0;
    unsigned long long idx = 0;
    if (!v123_read(hp, base + tls_rva + 0x10, &idx, 8)) return 0;   // +0x10 = AddressOfIndex
    return idx;
}

// Executa fn() no alvo e captura o retorno num slot remoto. Mesmo padrao do stub de execucao:
// preserva registradores volateis, alinha a pilha e devolve o controle ao Rip original.
static int v126_call_capture(HANDLE hp, DWORD tid, unsigned long long fn, unsigned long long slot_va,
                             unsigned long long orig_rip, SysStubs* sy) {
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V126 TLS_CALL_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long b = (unsigned long long)(uintptr_t)block;
    unsigned long long code = b + 0x200;
    unsigned char c[96]; int k = 0;
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;                     // push rax,rcx,rdx
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;      // push r8,r9
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x20;      // sub rsp,0x20
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &fn, 8); k += 8;     // mov rax, fn
    c[k++] = 0xFF; c[k++] = 0xD0;                                    // call rax
    c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &slot_va, 8); k += 8;// mov [slot], rax
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x20;      // add rsp,0x20
    c[k++] = 0x41; c[k++] = 0x59; c[k++] = 0x41; c[k++] = 0x58;      // pop r9,r8
    c[k++] = 0x5A; c[k++] = 0x59; c[k++] = 0x58;                     // pop rdx,rcx,rax
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xE0;                                    // jmp orig_rip
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) {
        printf("V126 TLS_CALL_FAIL: WriteProcessMemory err=%lu\n", GetLastError());
        VirtualFreeEx(hp, block, 0, MEM_RELEASE);
        return 0;
    }
    unsigned long long o = 0;
    if (!v123_poke_full(hp, tid, sy, code, &o)) return 0;
    printf("V126 TLS_CALL stub=0x%llX (%d B) fn=0x%llX tid=%lu orig_rip=0x%llX\n", code, k, fn, tid, o);
    return 1;
}

// v1.27) SEH: o loader registra a tabela de excecoes da imagem (.pdata -> RtlAddFunctionTable).
// Sem isso, QUALQUER excecao dentro do DllMain mapeado nao tem unwind -> 0xC0000005. Medido no v1.26:
// hv1_native.dll tem 4224 RUNTIME_FUNCTION e o modo B morria com AV imediato.
// ------------------------------------------------------------------------------------------
typedef LONG(NTAPI* pV127AddFnTable)(void*, unsigned long, unsigned long long);

// chama fn(a1,a2,a3) no alvo e captura o retorno (rcx/rdx/r8 -> convencao x64)
static int v127_call_capture3(HANDLE hp, DWORD tid, unsigned long long fn,
                              unsigned long long a1, unsigned long long a2, unsigned long long a3,
                              unsigned long long slot_va, unsigned long long orig_rip, SysStubs* sy) {
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V127 SEH_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long b = (unsigned long long)(uintptr_t)block;
    unsigned long long code = b + 0x200;
    unsigned char c[512]; int k = 0;
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x20;
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &a1, 8); k += 8;      // rcx
    c[k++] = 0x48; c[k++] = 0xBA; memcpy(c + k, &a2, 8); k += 8;      // rdx
    c[k++] = 0x49; c[k++] = 0xB8; memcpy(c + k, &a3, 8); k += 8;      // r8
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &fn, 8); k += 8;      // rax
    c[k++] = 0xFF; c[k++] = 0xD0;                                     // call rax
    c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &slot_va, 8); k += 8; // mov [slot], rax
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x20;
    c[k++] = 0x41; c[k++] = 0x59; c[k++] = 0x41; c[k++] = 0x58;
    c[k++] = 0x5A; c[k++] = 0x59; c[k++] = 0x58;
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xE0;
    if (k > (int)sizeof(c)) { printf("V127 EXEC_FAIL: stub %d B > buffer %d\n", k, (int)sizeof(c)); return 0; }
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) {
        printf("V127 SEH_FAIL: WriteProcessMemory err=%lu\n", GetLastError());
        VirtualFreeEx(hp, block, 0, MEM_RELEASE);
        return 0;
    }
    unsigned long long o = 0;
    if (!v123_poke_full(hp, tid, sy, code, &o)) return 0;
    printf("V127 SEH_CALL stub=0x%llX (%d B) fn=0x%llX args=[0x%llX,0x%llX,0x%llX] tid=%lu\n",
           code, k, fn, a1, a2, a3, tid);
    return 1;
}

// ============================================================================
// v1.27b) VEH + SECAO COMPARTILHADA: nomear a causa do crash com NUMBER.
// ============================================================================
// Por que secao compartilhada: o host morre em 150-200 ms; ler memoria DO ALVO depois da morte
// devolve zero (foi a ambiguidade do v1.26: "progresso=0" nao distinguia nao-entrou de morreu).
// O buffer vive numa SECAO mapeada nos dois lados: o handler escreve no alvo, nos lemos do NOSSO
// lado, com o host morto ou nao.
//
// Layout (u64 cada):
//   0x00 code   0x08 ex_addr  0x10 rip   0x18 rsp   0x20 tid   0x28 ts_ms
//   0x30 count  0x38 param0   0x40 param1           0x50 magic
#define V127_VEH_MAGIC 0x484730312D564548ULL   // "HEV-1G0H"

struct V127Shm {
    HANDLE mapping;
    void*  local;
    unsigned long long remote;
    int ok;
};

typedef LONG(NTAPI* pV127MapView)(HANDLE, HANDLE, PVOID*, ULONG_PTR, SIZE_T, void*, SIZE_T*,
                                  int, unsigned long, unsigned long);

static int v127_shm_prepare(V127Shm* s, HANDLE hp) {
    memset(s, 0, sizeof(*s));
    const SIZE_T SZ = 0x1000;
    char name[96];
    _snprintf_s(name, sizeof(name), _TRUNCATE, "Global\\hv127_veh_%lu", (unsigned long)GetCurrentProcessId());
    s->mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)SZ, name);
    if (!s->mapping) { printf("V127 VEH_FAIL: CreateFileMapping err=%lu\n", GetLastError()); return 0; }
    s->local = MapViewOfFile(s->mapping, FILE_MAP_ALL_ACCESS, 0, 0, SZ);
    if (!s->local) { printf("V127 VEH_FAIL: MapViewOfFile err=%lu\n", GetLastError()); return 0; }
    memset(s->local, 0, SZ);
    unsigned long long magic = V127_VEH_MAGIC;
    memcpy((unsigned char*)s->local + 0x50, &magic, 8);

    HMODULE nt = GetModuleHandleA("ntdll.dll");
    PVOID fn = nt ? (PVOID)GetProcAddress(nt, "NtMapViewOfSection") : NULL;
    unsigned long ssn = 0;
    if (!fn || !resolve_ssn(fn, &ssn)) { printf("V127 VEH_FAIL: NtMapViewOfSection\n"); return 0; }
    pV127MapView mapsec = (pV127MapView)make_sys_stub(ssn);
    void* base = NULL;
    SIZE_T view = SZ;
    LONG st = mapsec(s->mapping, hp, &base, 0, SZ, NULL, &view, 1 /*ViewShare*/, 0, PAGE_READWRITE);
    printf("V127 VEH_SHM secao=%s local=%p remoto=0x%llX NtMapViewOfSection=0x%08lX\n",
           name, s->local, (unsigned long long)(uintptr_t)base, (unsigned long)st);
    if (st < 0 || !base) return 0;
    s->remote = (unsigned long long)(uintptr_t)base;
    s->ok = 1;
    return 1;
}

// ------------------------------------------------------------------------------------------
// Handler do VEH (roda NO ALVO). Escreve tudo na secao e devolve EXCEPTION_CONTINUE_SEARCH (0):
// a excecao NAO e' suprimida — o crash acontece e o log sobrevive.
// ------------------------------------------------------------------------------------------
struct V127Emit {
    unsigned char p[512];
    int n;
    unsigned long long base;
};

static void v127e_b(V127Emit* e, unsigned char x) { e->p[e->n++] = x; }

// store de 64 bits em [rip+disp32] (disp calculado daqui ate' o fim da instrucao)
static void v127e_store_rip(V127Emit* e, unsigned long long target, int reg) {
    static const unsigned char op2[5] = { 0x05, 0x0D, 0x15, 0x05, 0x0D };   // rax rcx rdx r8 r9
    static const unsigned char rex[5] = { 0x48, 0x48, 0x48, 0x4C, 0x4C };
    unsigned long long instr = e->base + (unsigned long long)e->n;
    v127e_b(e, rex[reg]); v127e_b(e, 0x89); v127e_b(e, op2[reg]);
    int disp = (int)((long long)target - (long long)(instr + 7));   // v1.27c: REX+opcode+ModRM+disp32 = 7
                                                                    // (com 6 o alvo saia +1 byte: foi o
                                                                    // off-by-one medido no VEH_DUMP)
    memcpy(e->p + e->n, &disp, 4); e->n += 4;
}

static int v127_veh_handler(HANDLE hp, unsigned long long buf, unsigned long long tick_fn,
                            unsigned long long* code_out, int* size_out) {
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V127 VEH_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long code = (unsigned long long)(uintptr_t)block + 0x200;
    V127Emit e; memset(&e, 0, sizeof(e)); e.base = code;
    unsigned char imm[8];

    // v1.27b: PRIMEIRA escrita = marcador "entrou no handler". Se ele nao aparecer, o handler nao
    // rodou; se aparecer e o resto nao, o handler morreu ao escrever na secao.
    v127e_b(&e, 0x48); v127e_b(&e, 0xB8);
    { unsigned long long mk = 0x5A5A5A5AULL; memcpy(imm, &mk, 8); memcpy(e.p + e.n, imm, 8); e.n += 8; }
    v127e_store_rip(&e, buf + 0x58, 0);
    v127e_b(&e, 0x48); v127e_b(&e, 0x8B); v127e_b(&e, 0x01);            // mov rax,[rcx]  (ExceptionRecord)
    v127e_b(&e, 0x48); v127e_b(&e, 0x8B); v127e_b(&e, 0x51); v127e_b(&e, 0x08);   // mov rdx,[rcx+8] (ContextRecord)
    v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x00);            // mov r8,[rax]        -> code
    v127e_store_rip(&e, buf + 0x00, 3);
    v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x40); v127e_b(&e, 0x10);   // mov r8,[rax+0x10] -> ExceptionAddress
    v127e_store_rip(&e, buf + 0x08, 3);
    v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x82);
    { unsigned int d = 0xF8; memcpy(e.p + e.n, &d, 4); e.n += 4; }      // mov r8,[rdx+0xF8]  -> Rip
    v127e_store_rip(&e, buf + 0x10, 3);
    v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x82);
    { unsigned int d = 0x98; memcpy(e.p + e.n, &d, 4); e.n += 4; }      // mov r8,[rdx+0x98]  -> Rsp
    v127e_store_rip(&e, buf + 0x18, 3);
    v127e_b(&e, 0x65); v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x04); v127e_b(&e, 0x25);
    { unsigned int d = 0x48; memcpy(e.p + e.n, &d, 4); e.n += 4; }      // mov r8,gs:[0x48]   -> Tid
    v127e_store_rip(&e, buf + 0x20, 3);
    v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x40); v127e_b(&e, 0x20);   // param0
    v127e_store_rip(&e, buf + 0x38, 3);
    v127e_b(&e, 0x4C); v127e_b(&e, 0x8B); v127e_b(&e, 0x40); v127e_b(&e, 0x28);   // param1
    v127e_store_rip(&e, buf + 0x40, 3);
    // inc qword [rip+disp] -> count
    {
        unsigned long long instr = e.base + (unsigned long long)e.n;
        v127e_b(&e, 0x48); v127e_b(&e, 0xFF); v127e_b(&e, 0x05);
        int disp = (int)((long long)(buf + 0x30) - (long long)(instr + 7));
        memcpy(e.p + e.n, &disp, 4); e.n += 4;
    }
    v127e_b(&e, 0x48); v127e_b(&e, 0xB8); memcpy(imm, &tick_fn, 8); memcpy(e.p + e.n, imm, 8); e.n += 8;
    v127e_b(&e, 0xFF); v127e_b(&e, 0xD0);                              // call rax (GetTickCount64)
    v127e_store_rip(&e, buf + 0x28, 0);                                // ts_ms
    v127e_b(&e, 0x31); v127e_b(&e, 0xC0);                              // xor eax,eax
    v127e_b(&e, 0xC3);                                                 // ret
    if (e.n > (int)sizeof(e.p)) { printf("V127 VEH_FAIL: handler %d B > buffer\n", e.n); return 0; }
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)code, e.p, e.n, NULL)) {
        printf("V127 VEH_FAIL: WriteProcessMemory err=%lu\n", GetLastError()); return 0;
    }
    printf("V127 VEH_HANDLER code=0x%llX (%d B) buff=0x%llX tick=0x%llX\n", code, e.n, buf, tick_fn);
    { printf("V127 VEH_HANDLER_BYTES:"); for (int bi = 0; bi < e.n; bi++) printf(" %02X", e.p[bi]); printf("\n"); }
    printf("V127 VEH_SLOTS mark_target=0x%llX count_target=0x%llX (buf=0x%llX)\n",
           buf + 0x58, buf + 0x30, buf);
    *code_out = code;
    if (size_out) *size_out = e.n;
    return 1;
}

// ------------------------------------------------------------------------------------------
// Controle NEGATIVO: provoca um AV controlado no alvo para provar que a captura funciona.
// ------------------------------------------------------------------------------------------
static int v127_crash_stub(HANDLE hp, unsigned long long orig_rip, unsigned long long* out, int* sz) {
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) return 0;
    unsigned long long code = (unsigned long long)(uintptr_t)block + 0x200;
    unsigned char c[64]; int k = 0;
    unsigned long long bad = 0xDEAD0000ULL;
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &bad, 8); k += 8;   // mov rax, 0xDEAD0000
    c[k++] = 0x48; c[k++] = 0x8B; c[k++] = 0x00;                    // mov rax,[rax]  -> AV
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;
    c[k++] = 0xFF; c[k++] = 0xE0;                                   // jmp orig_rip (nunca chega)
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) return 0;
    printf("V127 VEH_CTRL stub_de_crash=0x%llX (%d B)\n", code, k);
    *out = code;
    if (sz) *sz = k;
    return 1;
}

// ------------------------------------------------------------------------------------------
// Leitura + classificacao (feita no INJETOR: o handler so' grava os brutos)
// ------------------------------------------------------------------------------------------
struct V127VehLog {
    unsigned long long code, ex_addr, rip, rsp, tid, ts_ms, count, p0, p1, magic, entered;
    int valid;
};

static int v127_veh_read(V127Shm* s, V127VehLog* o) {
    memset(o, 0, sizeof(*o));
    if (!s->ok || !s->local) return 0;
    unsigned char* b = (unsigned char*)s->local;
    memcpy(&o->code, b + 0x00, 8);
    memcpy(&o->ex_addr, b + 0x08, 8);
    memcpy(&o->rip, b + 0x10, 8);
    memcpy(&o->rsp, b + 0x18, 8);
    memcpy(&o->tid, b + 0x20, 8);
    memcpy(&o->ts_ms, b + 0x28, 8);
    memcpy(&o->count, b + 0x30, 8);
    memcpy(&o->p0, b + 0x38, 8);
    memcpy(&o->p1, b + 0x40, 8);
    memcpy(&o->magic, b + 0x50, 8);
    memcpy(&o->entered, b + 0x58, 8);
    o->valid = (o->magic == V127_VEH_MAGIC && o->count > 0) ? 1 : 0;
    return o->valid;
}

static void v127_classify(V127VehLog* L, unsigned long long map_lo, unsigned long long map_hi,
                          unsigned long long stub_lo, unsigned long long stub_hi,
                          unsigned long long nt_lo, unsigned long long nt_hi) {
    const char* cls = "[OTHER]";
    if (L->rip >= map_lo && L->rip < map_hi) cls = "[MAPPED]";
    else if (stub_lo && L->rip >= stub_lo && L->rip < stub_hi) cls = "[STUB]";
    else if (nt_lo && L->rip >= nt_lo && L->rip < nt_hi) cls = "[NTDLL]";
    printf("V127 VEH_LOG EXCEPTION_CODE=0x%08llX rip=0x%llX rsp=0x%llX tid=%llu ts=%llu count=%llu "
           "param0=0x%llX param1=0x%llX handler_entrou=0x%llX class=%s\n",
           L->code & 0xFFFFFFFFULL, L->rip, L->rsp, L->tid, L->ts_ms, L->count, L->p0, L->p1, L->entered, cls);
    printf("V127 VEH_RANGES mapped=[0x%llX,0x%llX) stub=[0x%llX,0x%llX) ntdll=[0x%llX,0x%llX)\n",
           map_lo, map_hi, stub_lo, stub_hi, nt_lo, nt_hi);
}

struct V126Census {
    unsigned long long image_base, size_of_image, entry_rva;
    int imports_dlls, imports_fns, delay_dlls, delay_fns;
    int crt_msvcrt, crt_vcruntime, crt_ucrt, crt_msvcp;
    int tls_dir, tls_callbacks;
    unsigned long long tls_raw_start, tls_raw_end, tls_index_va;
    unsigned long long tls_cb_rva[8];
    int pdata_entries;
    int self_getmodulehandle, self_getprocaddress, self_name_present;
    int peb_register, tls_exec;
    char names[64][40];
    int  name_counts[64];
};

static size_t v126_rva2off(PIMAGE_NT_HEADERS64 nt, unsigned int rva) {
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        unsigned int span = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + span)
            return (size_t)sec[i].PointerToRawData + (rva - sec[i].VirtualAddress);
    }
    return (size_t)rva;
}

static int v126_dump_deps(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { printf("V126 DEPS_FAIL: fopen(%s)\n", path); return 1; }
    fseek(f, 0, SEEK_END); long fsz = ftell(f); fseek(f, 0, SEEK_SET);
    if (fsz < 0x200) { fclose(f); printf("V126 DEPS_FAIL: arquivo pequeno\n"); return 1; }
    unsigned char* img = (unsigned char*)malloc((size_t)fsz);
    if (!img) { fclose(f); return 1; }
    size_t rd = fread(img, 1, (size_t)fsz, f);
    fclose(f);
    if (rd != (size_t)fsz) { free(img); return 1; }

    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { free(img); printf("V126 DEPS_FAIL: sem MZ\n"); return 1; }
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(img + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        free(img); printf("V126 DEPS_FAIL: nao e' PE32+\n"); return 1;
    }
    V126Census c; memset(&c, 0, sizeof(c));
    c.image_base = nt->OptionalHeader.ImageBase;
    c.size_of_image = nt->OptionalHeader.SizeOfImage;
    c.entry_rva = nt->OptionalHeader.AddressOfEntryPoint;
    printf("V126 DEPS file=%s bytes=%ld image_base=0x%llX size_of_image=0x%llX entry_rva=0x%llX mach=0x%X\n",
           path, fsz, c.image_base, c.size_of_image, c.entry_rva, nt->FileHeader.Machine);

    // ---- imports por DLL
    const IMAGE_DATA_DIRECTORY* idir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (idir->Size) {
        IMAGE_IMPORT_DESCRIPTOR* imp = (IMAGE_IMPORT_DESCRIPTOR*)(img + v126_rva2off(nt, idir->VirtualAddress));
        for (; imp->Name; imp++) {
            const char* dll = (const char*)img + v126_rva2off(nt, imp->Name);
            unsigned long long oft = imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk;
            IMAGE_THUNK_DATA64* th = (IMAGE_THUNK_DATA64*)(img + v126_rva2off(nt, (unsigned int)oft));
            int k = 0;
            for (; th->u1.AddressOfData; th++, k++) {
                if (!(th->u1.Ordinal & IMAGE_ORDINAL_FLAG64)) {
                    IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(img + v126_rva2off(nt, (unsigned int)th->u1.AddressOfData));
                    const char* nm = (const char*)ibn->Name;
                    if (!_stricmp(nm, "GetModuleHandleA") || !_stricmp(nm, "GetModuleHandleW") ||
                        !_stricmp(nm, "GetModuleHandleExA") || !_stricmp(nm, "GetModuleHandleExW")) c.self_getmodulehandle++;
                    if (!_stricmp(nm, "GetProcAddress")) c.self_getprocaddress++;
                }
            }
            printf("V126 DEPS IMPORT dll=%-22s funcoes=%d\n", dll, k);
            if (c.imports_dlls < 64) {
                strncpy_s(c.names[c.imports_dlls], sizeof(c.names[0]), dll, _TRUNCATE);
                c.name_counts[c.imports_dlls] = k;
                c.imports_dlls++;
            }
            c.imports_fns += k;
            if (!_stricmp(dll, "msvcrt.dll")) c.crt_msvcrt = 1;
            if (!_stricmp(dll, "vcruntime140.dll") || !_stricmp(dll, "vcruntime140_1.dll")) c.crt_vcruntime = 1;
            if (!_stricmp(dll, "ucrtbase.dll")) c.crt_ucrt = 1;
            if (!_strnicmp(dll, "msvcp", 5)) c.crt_msvcp = 1;
        }
    }
    printf("V126 DEPS CRT msvcrt=%d vcruntime140=%d ucrtbase=%d msvcp=%d -> crt=%s\n",
           c.crt_msvcrt, c.crt_vcruntime, c.crt_ucrt, c.crt_msvcp,
           (c.crt_msvcrt || c.crt_vcruntime || c.crt_ucrt || c.crt_msvcp) ? "dinamico" : "estatico");

    // ---- delay imports
    const IMAGE_DATA_DIRECTORY* ddir = &nt->OptionalHeader.DataDirectory[13];
    if (ddir->Size) {
        IMAGE_DELAYLOAD_DESCRIPTOR* dl = (IMAGE_DELAYLOAD_DESCRIPTOR*)(img + v126_rva2off(nt, ddir->VirtualAddress));
        for (; dl->DllNameRVA; dl++) {
            int rva_based = dl->Attributes.RvaBased ? 1 : 0;
            unsigned int nrva = rva_based ? dl->DllNameRVA : (unsigned int)(dl->DllNameRVA - (unsigned int)c.image_base);
            const char* dll = (const char*)img + v126_rva2off(nt, nrva);
            unsigned int int_rva = rva_based ? dl->ImportNameTableRVA : (unsigned int)(dl->ImportNameTableRVA - (unsigned int)c.image_base);
            IMAGE_THUNK_DATA64* th = (IMAGE_THUNK_DATA64*)(img + v126_rva2off(nt, int_rva));
            int k = 0;
            for (; th->u1.AddressOfData; th++, k++) {}
            printf("V126 DEPS DELAY dll=%-22s funcoes=%d rva_based=%d\n", dll, k, rva_based);
            c.delay_dlls++; c.delay_fns += k;
        }
    }
    if (!c.delay_dlls) printf("V126 DEPS DELAY nenhum\n");

    // ---- TLS (decisao: executar callbacks antes do DllMain?)
    const IMAGE_DATA_DIRECTORY* tdir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
    if (tdir->Size) {
        IMAGE_TLS_DIRECTORY64* tls = (IMAGE_TLS_DIRECTORY64*)(img + v126_rva2off(nt, tdir->VirtualAddress));
        c.tls_dir = 1;
        c.tls_raw_start = tls->StartAddressOfRawData;
        c.tls_raw_end = tls->EndAddressOfRawData;
        c.tls_index_va = tls->AddressOfIndex;
        printf("V126 DEPS TLS rva=0x%lX raw_start=0x%llX raw_end=0x%llX size=0x%llX index_va=0x%llX callbacks_va=0x%llX\n",
               (unsigned long)tdir->VirtualAddress, c.tls_raw_start, c.tls_raw_end,
               c.tls_raw_end - c.tls_raw_start, c.tls_index_va, tls->AddressOfCallBacks);
        if (tls->AddressOfCallBacks) {
            unsigned long long cbarr = tls->AddressOfCallBacks - c.image_base;   // VA no arquivo -> RVA
            unsigned long long* arr = (unsigned long long*)(img + v126_rva2off(nt, (unsigned int)cbarr));
            for (int i = 0; i < 8; i++) {
                unsigned long long cb = arr[i];
                if (!cb) break;
                c.tls_cb_rva[c.tls_callbacks++] = cb - c.image_base;
                printf("V126 DEPS TLS cb[%d]=0x%llX (rva=0x%llX)\n", i, cb, cb - c.image_base);
            }
        }
    } else {
        printf("V126 DEPS TLS diretorio ausente\n");
    }

    // ---- SEH: entradas de .pdata (RUNTIME_FUNCTION, 12 bytes cada)
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        char nm[9]; memset(nm, 0, 9); memcpy(nm, sec[i].Name, 8);
        if (!_strnicmp(nm, ".pdata", 6)) {
            c.pdata_entries = (int)(sec[i].SizeOfRawData / 12);
            printf("V126 DEPS PDATA .pdata raw=%lu entradas_RUNTIME_FUNCTION=%d\n",
                   (unsigned long)sec[i].SizeOfRawData, c.pdata_entries);
        }
    }

    // ---- auto-descoberta: procura o proprio nome dentro das secoes
    {
        const char* base_name = strrchr(path, '\\');
        base_name = base_name ? base_name + 1 : path;
        const char* slash = strrchr(path, '/');
        if (slash && slash + 1 > base_name) base_name = slash + 1;
        for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections && !c.self_name_present; i++) {
            if (!sec[i].SizeOfRawData) continue;
            char* hay = (char*)img + sec[i].PointerToRawData;
            size_t n = sec[i].SizeOfRawData;
            size_t bl = strlen(base_name);
            for (size_t off = 0; off + bl < n; off++) {
                if (!_strnicmp(hay + off, base_name, bl)) { c.self_name_present = 1; break; }
            }
        }
        printf("V126 DEPS SELFREF getmodulehandle=%d getprocaddress=%d nome_proprio_nas_secoes=%d (nome=%s)\n",
               c.self_getmodulehandle, c.self_getprocaddress, c.self_name_present, base_name);
    }

    c.tls_exec = c.tls_callbacks ? 1 : 0;
    c.peb_register = (c.self_getmodulehandle > 0 || c.self_name_present) ? 1 : 0;
    printf("V126 DEPS DECISION peb_register=%d tls_exec=%d delay=%d seh_entries=%d crt_dinamico=%d\n",
           c.peb_register, c.tls_exec, c.delay_dlls, c.pdata_entries,
           (c.crt_msvcrt || c.crt_vcruntime || c.crt_ucrt || c.crt_msvcp) ? 1 : 0);
    free(img);
    return 0;
}

// ------------------------------------------------------------------------------------------
// REGISTRO SINTETICO NO PEB (LDR_DATA_TABLE_ENTRY): sem isso, GetModuleHandle("nome") da propria
// DLL e qualquer auto-descoberta por LDR falham (a imagem existe mas nao esta' na lista).
// Insere na InLoadOrderModuleList e na InMemoryOrderModuleList.
// ------------------------------------------------------------------------------------------
static int v126_peb_register(HANDLE hp, unsigned long long base, unsigned long long size,
                             unsigned long long entry, const wchar_t* name) {
    struct { ULONG_PTR ExitStatus, PebBase, Affinity, Priority, Pid, Inherited; } pbi;
    memset(&pbi, 0, sizeof(pbi));
    typedef LONG(WINAPI* pQIP)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    pQIP qip = nt ? (pQIP)GetProcAddress(nt, "NtQueryInformationProcess") : NULL;
    if (!qip) return 0;
    if (qip(hp, 0, &pbi, (ULONG)sizeof(pbi), NULL) < 0 || !pbi.PebBase) return 0;
    unsigned long long ldr = 0;
    if (!v123_read(hp, pbi.PebBase + 0x18, &ldr, 8) || !ldr) { printf("V126 PEB_FAIL: Ldr\n"); return 0; }
    unsigned long long in_load = ldr + 0x10, in_mem = ldr + 0x20, in_init = ldr + 0x30;

    // bloco remoto: entry (0x140) + buffers dos nomes (64 wchars cada)
    void* blk = VirtualAllocEx(hp, NULL, 0x400, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!blk) { printf("V126 PEB_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long blkva = (unsigned long long)(uintptr_t)blk;
    unsigned long long entry_va = blkva;
    unsigned long long full_va  = blkva + 0x200;
    unsigned long long base_va  = blkva + 0x300;
    SIZE_T wlen = (wcslen(name) + 1) * 2;
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)full_va, name, wlen, NULL) ||
        !WriteProcessMemory(hp, (void*)(uintptr_t)base_va, name, wlen, NULL)) {
        printf("V126 PEB_FAIL: WriteProcessMemory(nome) err=%lu\n", GetLastError());
        return 0;
    }
    unsigned char e[0x140];
    memset(e, 0, sizeof(e));
    // InLoadOrderLinks(0x00) | InMemoryOrderLinks(0x10) | InInitializationOrderLinks(0x20)
    // DllBase 0x30 | EntryPoint 0x38 | SizeOfImage 0x40 | FullDllName 0x48 | BaseDllName 0x58
    auto put64 = [&](int off, unsigned long long v) { memcpy(e + off, &v, 8); };
    auto put16 = [&](int off, unsigned short v) { memcpy(e + off, &v, 2); };
    auto put32 = [&](int off, unsigned int v) { memcpy(e + off, &v, 4); };
    // v1.27: as TRES listas do PEB_LDR_DATA tem pares de LIST_ENTRY proprios no entry. Religar so' a
    // InLoadOrder (v1.26) deixava InMemoryOrder/InInitializationOrder com ponteiros do no' errado, e
    // um walker dessas listas (inclusive o Toolhelp usado por module_base_in) batia em entrada
    // inconsistente -> module_base_in("ntdll.dll") falhava -> cands=0 e o DllMain nunca era executado.
    struct { unsigned long long head; int off; } lists[3];
    lists[0].head = in_load; lists[0].off = 0x00;
    lists[1].head = in_mem;  lists[1].off = 0x10;
    lists[2].head = in_init; lists[2].off = 0x20;
    for (int li = 0; li < 3; li++) {
        unsigned long long fl = 0;
        if (!v123_read(hp, lists[li].head, &fl, 8) || !fl) {
            printf("V126 PEB_FAIL: lista %d ilegivel (head=0x%llX)\n", li, lists[li].head);
            return 0;
        }
        put64(lists[li].off + 0x00, fl);
        put64(lists[li].off + 0x08, lists[li].head);
        if (!WriteProcessMemory(hp, (void*)(uintptr_t)(fl + 8), &entry_va, 8, NULL) ||
            !WriteProcessMemory(hp, (void*)(uintptr_t)lists[li].head, &entry_va, 8, NULL)) {
            printf("V126 PEB_FAIL: relink lista %d err=%lu\n", li, GetLastError());
            return 0;
        }
    }
    put64(0x30, base);
    put64(0x38, entry);
    put32(0x40, (unsigned int)size);
    put32(0x44, 0x00000004);                          // v1.27: Flags = LDRP_IMAGE_DLL
    put16(0x48, (unsigned short)wlen); put16(0x4A, (unsigned short)wlen);
    put64(0x50, full_va);
    put16(0x58, (unsigned short)wlen); put16(0x5A, (unsigned short)wlen);
    put64(0x60, base_va);
    if (!WriteProcessMemory(hp, (void*)(uintptr_t)entry_va, e, sizeof(e), NULL)) {
        printf("V126 PEB_FAIL: WriteProcessMemory(entry) err=%lu\n", GetLastError()); return 0;
    }
    unsigned long long chk = 0;
    v123_read(hp, in_load, &chk, 8);
    printf("V126 PEB_REGISTER entry=0x%llX nome=%ls base=0x%llX size=0x%llX entry_point=0x%llX "
           "head_flink=0x%llX flags=0x4 listas=3 ok=%d\n",
           entry_va, name, base, size, entry, chk, (chk == entry_va) ? 1 : 0);
    return (chk == entry_va) ? 1 : 0;
}
#endif
