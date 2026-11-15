// rbx_offsets_luau.h — offsets da VM Luau do cliente + layout de lua_State/ExtraSpace.
// SEPARADO de rbx_offsets.h de proposito: rbx_offsets.h entra no build do painel/CLI, e um cabecalho
// novo incluido num .cpp ja' compilado mudaria o hash do binario publicado (e o verify-all exige
// hash da build == binario em uso). Este arquivo e' consumido pelo modulo in-process de P1.1..P1.4;
// quando o primeiro modulo que o incluir for compilado, funda as duas tabelas num cabecalho unico.
//
// Build: version-4ea8e85481e34f46 (canal 0.747.0.7471481).
// Fonte: dump por-build de github.com/codexvsberserkerxylo/offsets (versions/version-<hash>) para a
// MESMA hash, reconferido por medicao propria (roblox/tool/probes/findstate.py --anchors).
// Medicao, cadeia e aceitacao: docs/VM-P1-lua_state.md.
//
// REGRA: RVA e' por build; ponteiro de objeto e' por processo. Nunca guarde ponteiro medido aqui.
#pragma once

#ifndef RBX_OFF_FDM_PTR
// rbx_offsets.h nao incluido: repetimos o minimo para este cabecalho se bastar sozinho.
#endif

// --- Luau (RVA de codigo) ---------------------------------------------------------------------
#define LUAU_RVA_luaD_throw            0x266A470  // reconferido: bytes == AOB 2024 (48 83 EC 58 44 8B C2 48 8B D1 48 8D 4C 24 20 E8)
#define LUAU_RVA_luaD_rawrunprotected  0x266A440
#define LUAU_RVA_lua_pushthread        0x26642E0
#define LUAU_RVA_lua_newstate          0x2672AA0
#define LUAU_RVA_f_luaopen             0x2670A90
#define LUAU_RVA_luau_execute          0x26A91B0
#define LUAU_RVA_loadsafe              0x2691BD0  // NAO E' luau_load(L,chunkname,data,size,env). Refutado em 2026-11-15 por dump: a funcao le o 2o argumento como STRUCT (+0x18/+0x30/+0x38=data/+0x40=tamanho/+0x48) e morre em movzx [rdi] com rdx=char* (AV 0xC0000005 em RVA 0x2691C19). Evidencia: docs/P1.2b-FLASH-2026-11-15.md §5. Caminho de CONTAINER de bytecode, nao API do Luau
#define LUAU_RVA_luaVM_load            0x42C8020  // wrapper do engine (container de bytecode). NOACCESS no pid 20520, legivel no 13664
#define LUAU_RVA_lua_createtable       0x14B1640
#define LUAU_RVA_GetLuaStateForInstance 0x148E350 // rota alternativa ao lua_State. Legivel no pid 20520, NOACCESS no 13664
#define LUAU_RVA_OpcodeLookupTable     0x7419400
#define LUAU_RVA_OpcodeDecodeTable     0x7419500
// LEI DE ENCODING (derivada e provada, ver docs/VM-P1-lua_state.md secao 6):
//   encoded = OpcodeLookupTable[(op * 227) & 0xFF]      // bytecode nosso -> o que o cliente executa
//   op      = OpcodeDecodeTable[encoded]                // bytecode do cliente -> opcode real
// Prova: D[L[(op*227)&0xFF]] == op nos 256 opcodes, e 227 e' o UNICO multiplicador impar (1..255)
// que fecha. As tabelas sao permutacoes de 0..255; NAO sao inversas uma da outra (a multiplicacao
// esta no indice de L). Ler sempre do processo desta build: sao por-build.
#define LUAU_RVA_str_bytecode_mismatch 0x7419604  // "bytecode version mismatch" (match byte a byte)
#define LUAU_RVA_str_RSB1              0x68CD6B4  // "RSB1" (match byte a byte)
#define LUAU_RVA_luaT_typenames        0x69919E0  // const char*[] : 9 == "thread" (calibra o tt)

// --- Task do engine (o scheduler e' quem executa, nao lua_pcall) -------------------------------
#define RBX_RVA_Task_defer             0x43BAAD0
#define RBX_RVA_Task_spawn             0x43BAFB0
#define RBX_RVA_Task_wait              0x43BB7C0
#define RBX_RVA_ScriptContext_Resume   0x4379900
#define RBX_RVA_whjs_step              0x43B00A0  // WaitingHybridScriptsJob::Step (escolhe o thread)

// --- struct lua_State (medido) -----------------------------------------------------------------
#define LS_OFF_tt        0x00   // u8; 9 == LUA_TTHREAD nesta build (indice de luaT_typenames)
#define LS_OFF_memcat    0x01
#define LS_OFF_marked    0x02
#define LS_OFF_userdata  0x10   // RobloxExtraSpace*
#define LS_OFF_global    0x60   // global_State* ; delta global-L medido == 0x90 (LG{ls;gs})
#define LS_OFF_gt        0x78   // LuaTable* das globais (contem "game","workspace","Instance","task")
#define LS_SIZE          0x88   // 136

// --- struct global_State -----------------------------------------------------------------------
#define GS_OFF_mainthread 0x1E0  // lua_State* -> volta para o L da main thread (teste T2)
#define GS_OFF_registry   0x620
#define GS_OFF_strt       0x028
#define LG_DELTA          0x90

// --- struct RobloxExtraSpace (em *(L+LS_OFF_userdata)) -----------------------------------------
#define ES_OFF_next           0x00
#define ES_OFF_container      0x08  // lista intrusiva (contagem em +0x00 do container)
#define ES_OFF_prev           0x10
#define ES_OFF_shared         0x18  // shared_ptr<Shared> (ptr), ctrl em +0x20
#define ES_OFF_scriptContext  0x28
#define ES_OFF_identity_type  0x48  // u32. MEDIDO em 64/64 threads do jogo: 3
#define ES_OFF_identity_asset 0x50  // u64
#define ES_OFF_capabilities   0x98  // u64. MEDIDO em 64/64 threads do jogo: 0x303FFFFFFFFFFF0B
#define ES_SIZE               0xB8

// --- struct Shared (em *(ES+ES_OFF_shared)) ----------------------------------------------------
#define SH_OFF_scriptContext  0x08  // == WaitingHybridScriptsJob+0x1C0 (ScriptContext Instance)
#define SH_OFF_scriptVmState  0x10
#define SH_OFF_engineContext  0x18
#define SH_OFF_threadCount    0x30  // i32; igual ao campo de contagem do container

// --- LuaTable / TValue / TString ---------------------------------------------------------------
#define TBL_OFF_tt        0x00  // 6 == LUA_TTABLE
#define TBL_OFF_lsizenode 0x05
#define TBL_OFF_sizearray 0x08
#define TBL_OFF_node      0x28
#define TV_OFF_tt         0x0C  // i32; 5 == LUA_TSTRING
#define TV_SIZE           0x10
#define NODE_SIZE         0x20  // LuaNode = TValue val + TValue key
#define TSTR_OFF_len      0x14  // u32 (plaintext)
#define TSTR_OFF_data     0x18  // char[] (plaintext). hash @0x10 e' cifrado por build: nao usar

#define LUA_T_VAL_STRING  5
#define LUA_T_VAL_TABLE   6
#define LUA_T_VAL_THREAD  9     // nesta build, conforme luaT_typenames
