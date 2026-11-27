// oracle_layout.cpp — ORDEM v1.46 D1 fase 1: ORACULO PROPRIO.
// Mede, por offsetof E por endereco real, os offsets que as rotas anteriores PRESUMIRAM (herdados de
// nota/dumper) e PROVA o laco L -> G(L)->gt -> no da chave "game" -> value == VA conhecida, no MEU
// processo. Grava C:/hv/oracle_offsets.json para a fase 2 (cliente) consumir.
//
// Nao toca o cliente. Controles: (i) "workspace" tem de devolver VA_B e nunca VA_A; (ii) estado novo SEM a
// chave da 0 achados; (iii) o offset do payload e' MEDIDO (varredura do no atras do qword de VA_A), nao lido
// de union.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <windows.h>

#include "lua.h"
#include "lstate.h"
#include "lobject.h"
#include "ltable.h"

// lua_newstate com alocador proprio: evita luaL_newstate (lauxlib.h nao esta em VM/include nesta arvore)
static void* oracle_alloc(void*, void* p, size_t, size_t nsz)
{
    if (nsz == 0)
    {
        free(p);
        return NULL;
    }
    return realloc(p, nsz);
}

static const unsigned long long VA_A = 0x1122334455667788ull;
static const unsigned long long VA_B = 0x99AABBCCDDEEFF00ull;

// varre os bytes de um no atras de um qword e devolve o offset (ou -1)
static int find_qword(const void* base, int n, unsigned long long v)
{
    const unsigned char* p = (const unsigned char*)base;
    for (int i = 0; i + 8 <= n; i++)
    {
        unsigned long long x;
        memcpy(&x, p + i, 8);
        if (x == v)
            return i;
    }
    return -1;
}

int main()
{
    FILE* j = fopen("C:/hv/oracle_offsets.json", "w");
    if (!j)
    {
        printf("FALHA ao abrir C:/hv/oracle_offsets.json\n");
        return 2;
    }

    // ---------------- offsets de compilacao
    const size_t szLS = sizeof(lua_State);
    const size_t offGlobal = offsetof(lua_State, global);
    const size_t offGt = offsetof(lua_State, gt);          // MEDIDO: nesta arvore o gt esta no lua_State
    const size_t offGtGS = 0;                              // global_State nao tem gt aqui (medido: C2039)
    const size_t tsAtom = offsetof(TString, atom), tsNext = offsetof(TString, next);
    const size_t tsHash = offsetof(TString, hash), tsLen = offsetof(TString, len);
    const size_t tsData = offsetof(TString, data);
    const size_t szTV = sizeof(TValue), tvTt = offsetof(TValue, tt);
    const size_t szTK = sizeof(TKey);
    const size_t tbNode = offsetof(LuaTable, node), tbLsizenode = offsetof(LuaTable, lsizenode);
    const size_t tbSizearray = offsetof(LuaTable, sizearray), tbArray = offsetof(LuaTable, array);
    const size_t szNode = sizeof(LuaNode), ndVal = offsetof(LuaNode, val), ndKey = offsetof(LuaNode, key);

    printf("=== OFFSETS (offsetof, medidos nesta build do Luau) ===\n");
    printf("sizeof(lua_State)          = 0x%zX\n", szLS);
    printf("offsetof(lua_State,global) = 0x%zX\n", offGlobal);
    printf("offsetof(global_State,gt)  = 0x%zX\n", offGt);
    printf("TString: atom=0x%zX next=0x%zX hash=0x%zX len=0x%zX data=0x%zX\n", tsAtom, tsNext, tsHash, tsLen, tsData);
    printf("TValue: sizeof=0x%zX tt=0x%zX | TKey sizeof=0x%zX\n", szTV, tvTt, szTK);
    printf("LuaTable: node=0x%zX lsizenode=0x%zX sizearray=0x%zX array=0x%zX\n", tbNode, tbLsizenode, tbSizearray, tbArray);
    printf("LuaNode: sizeof=0x%zX val=0x%zX key=0x%zX\n", szNode, ndVal, ndKey);

    // ---------------- runtime: cria estado, poe as chaves, prova o laco
    lua_State* L = lua_newstate(oracle_alloc, NULL);
    if (!L)
    {
        printf("FALHA luaL_newstate\n");
        return 3;
    }
    lua_pushlightuserdata(L, (void*)(uintptr_t)VA_A);
    lua_setglobal(L, "game");
    lua_pushlightuserdata(L, (void*)(uintptr_t)VA_B);
    lua_setglobal(L, "workspace");

    global_State* g = L->global;
    const long long deltaGL = (long long)((uintptr_t)g - (uintptr_t)L);
    LuaTable* gt = L->gt;
    printf("\n=== RUNTIME ===\n");
    printf("L=0x%llX g=0x%llX  global-L=0x%llX  gt=0x%llX\n",
        (unsigned long long)(uintptr_t)L, (unsigned long long)(uintptr_t)g, (unsigned long long)deltaGL,
        (unsigned long long)(uintptr_t)gt);
    printf("gt->lsizenode=%u  gt->node=0x%llX\n", (unsigned)gt->lsizenode,
        (unsigned long long)(uintptr_t)gt->node);

    int n = 1 << gt->lsizenode;
    long long nodeGame = -1, nodeWs = -1;
    int payloadOff = -1;
    unsigned long long gotA = 0, gotB = 0;
    for (int i = -1; i < n; i++)
    {
        const LuaNode* nd = (i < 0) ? gt->node : &gt->node[i];   // i=-1 usa o dummynode
        int idx = i;
        const TValue* k = (const TValue*)((const char*)nd + ndKey);
        if (ttype(k) != LUA_TSTRING)
            continue;
        TString* ts = tsvalue(k);
        const char* s = getstr(ts);
        if (!s)
            continue;
        // o payload do TValue nao e' "ndVal+8": tt mora em +0xC, entao o qword do valor esta' em ndVal+0.
        // Prova empirica: procurar o qword do VA esperado dentro do no.
        int poff = find_qword(nd, (int)szNode, (strcmp(s, "game") == 0) ? VA_A : VA_B);
        unsigned long long payload = 0;
        if (poff < 0)
            poff = ndVal;                       // cai no inicio do val para reportar honestamente
        memcpy(&payload, (const char*)nd + poff, 8);
        if (strcmp(s, "game") == 0)
            payloadOff = poff;
        if (strcmp(s, "game") == 0)
        {
            nodeGame = idx;
            gotA = payload;
        }
        else if (strcmp(s, "workspace") == 0)
        {
            nodeWs = idx;
            gotB = payload;
        }
    }
    printf("no 'game'      = %lld  value=0x%llX (esperado 0x%llX) -> %s\n", nodeGame, gotA, VA_A,
        (gotA == VA_A) ? "OK" : "FALHOU");
    printf("no 'workspace' = %lld  value=0x%llX (esperado 0x%llX) -> %s\n", nodeWs, gotB, VA_B,
        (gotB == VA_B) ? "OK" : "FALHOU");
    printf("offset do payload DENTRO do no (varredura do qword de VA_A) = %d (0x%X)\n", payloadOff, payloadOff);

    if (nodeGame >= 0)
    {
        const LuaNode* nd = &gt->node[nodeGame];
        printf("hex do no 'game' (%d bytes):\n", (int)szNode);
        const unsigned char* p = (const unsigned char*)nd;
        for (int i = 0; i < (int)szNode; i += 16)
        {
            printf("  %p:", (const void*)(p + i));
            for (int b = 0; b < 16 && i + b < (int)szNode; b++)
                printf(" %02X", p[i + b]);
            printf("\n");
        }
    }


// par [L+k] -> Q com [Q+0] == L: MEDIR quais k casam (a nota assume 0x80; provar nesta build)
    printf("\n=== PAR [L+k] -> Q, [Q+0]==L ===\n");
    int pairOff = -1;
    for (int k = 0; k <= 0x100; k += 8)
    {
        unsigned long long v = 0;
        memcpy(&v, (const char*)L + k, 8);
        if (v < 0x10000 || v > 0x7FFFFFFFFFFFULL)
            continue;
        // leitura GUARDADA: o ponteiro de um estado pode cair em pagina nao mapeada/guardada
        MEMORY_BASIC_INFORMATION mbi2 = {0};
        if (!VirtualQuery((const void*)(uintptr_t)v, &mbi2, sizeof(mbi2)))
            continue;
        if (mbi2.State != MEM_COMMIT || (mbi2.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            continue;
        unsigned long long back = 0;
        memcpy(&back, (const void*)(uintptr_t)v, 8);
        if (back == (unsigned long long)(uintptr_t)L)
        {
            printf("  k=0x%X -> 0x%llX [Q+0]==L  OK\n", k, v);
            if (pairOff < 0)
                pairOff = k;
        }
    }
    printf("par encontrado em k=%d (0x%X); -1 = nao existe nesta build\n", pairOff, pairOff);

    // contraprova (ii): estado NOVO sem as chaves -> 0 achados
    lua_State* L2 = lua_newstate(oracle_alloc, NULL);
    int found2 = 0;
    if (L2)
    {
        global_State* g2 = L2->global;
        LuaTable* gt2 = L2->gt;
        int n2 = 1 << gt2->lsizenode;
        for (int i = -1; i < n2; i++)
        {
            const LuaNode* nd = (i < 0) ? gt2->node : &gt2->node[i];
            const TValue* k = (const TValue*)((const char*)nd + ndKey);
            if (ttype(k) != LUA_TSTRING)
                continue;
            const char* s = getstr(tsvalue(k));
            if (s && (strcmp(s, "game") == 0 || strcmp(s, "workspace") == 0))
                found2++;
        }
    }
    printf("\nCONTROLE estado_novo_sem_chaves: achados=%d (esperado 0)\n", found2);

    // ---------------- JSON para a fase 2
    fprintf(j, "{\n");
    fprintf(j, "  \"luau_repo\": \"C:/hv/luau\",\n");
    fprintf(j, "  \"sizeof_lua_State\": %zu,\n", szLS);
    fprintf(j, "  \"off_lua_State_global\": %zu,\n", offGlobal);
    fprintf(j, "  \"global_minus_L\": %lld,\n", deltaGL);
        fprintf(j, "  \"off_lua_State_gt\": %zu,\n", offGt);
    fprintf(j, "  \"tstring\": {\"atom\": %zu, \"next\": %zu, \"hash\": %zu, \"len\": %zu, \"data\": %zu},\n",
        tsAtom, tsNext, tsHash, tsLen, tsData);
    fprintf(j, "  \"tvalue\": {\"size\": %zu, \"tt\": %zu},\n", szTV, tvTt);
    fprintf(j, "  \"tkey_size\": %zu,\n", szTK);
    fprintf(j, "  \"luatable\": {\"node\": %zu, \"lsizenode\": %zu, \"sizearray\": %zu, \"array\": %zu},\n",
        tbNode, tbLsizenode, tbSizearray, tbArray);
    fprintf(j, "  \"luanode\": {\"size\": %zu, \"val\": %zu, \"key\": %zu},\n", szNode, ndVal, ndKey);
    fprintf(j, "  \"payload_off_in_node\": %d,\n", payloadOff);
    fprintf(j, "  \"loop_closed\": %s,\n", (gotA == VA_A && nodeGame >= 0) ? "true" : "false");
    fprintf(j, "  \"workspace_ok\": %s,\n", (gotB == VA_B && nodeWs >= 0) ? "true" : "false");
    fprintf(j, "  \"fresh_state_found\": %d,\n", found2);
    fprintf(j, "  \"va_a\": \"0x%llX\", \"va_b\": \"0x%llX\"\n", VA_A, VA_B);
    fprintf(j, "}\n");
    fclose(j);
    printf("\nJSON gravado em C:/hv/oracle_offsets.json\n");

    const bool ok = (gotA == VA_A && nodeGame >= 0 && gotB == VA_B && found2 == 0 && payloadOff >= 0);
    printf("ORACLE VERDICT %s\n", ok ? "LACO_FECHADO" : "INSTRUMENTO_INVALIDO");
    return ok ? 0 : 4;
}