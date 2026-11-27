// build_detector.h — identifica a build do cliente Roblox SEM depender de RVA.
//
// Três fontes, em ordem de confiabilidade (todas medidas, nenhuma inferida):
//   1. recurso de versão do PRÓPRIO módulo (GetFileVersionInfo): "0.746.0.7461267";
//   2. caminho do módulo: ...\Versions\version-<hash>\RobloxPlayerBeta.exe -> hash;
//   3. nome do log mais recente em %LOCALAPPDATA%\Roblox\logs (0.746.0.7461267_..._Player_*.log).
//
// Nada aqui escolhe RVA: a tabela por build (rva_table) só é usada como FALLBACK quando a
// calibração estrutural falha, e o JSON diz qual dos dois caminhos foi usado.
#pragma once
#include <windows.h>

#define BD_MAX_TABLE 8

struct BdEntry {
    char version[32];              // "0.747.0.7471481"
    char hash[48];                 // "version-4ea8e85481e34f46" (sem o prefixo)
    unsigned long long rawrun_rva; // 0 = desconhecido
    unsigned long long throw_rva;
    unsigned long long f_call_rva;
    const char* source;            // "medido em 2026-11-15 (docs/P1.8...)"
};

struct BdReport {
    char version[32];              // melhor valor conhecido (recurso do módulo OU log, ver version_source)
    char version_source[12];       // "resource" | "log" | "none"
    int  version_trusted;          // 1 = a versão veio do PRÓPRIO módulo (pode casar a tabela)
    char hash[48];                 // hash do caminho, sem prefixo "version-"
    char module_path[512];
    int  from_version_resource;    // 1 = versão veio do recurso PE
    int  from_path;                // 1 = hash veio do caminho
    int  from_log;                 // 1 = versão veio do nome do log
    int  table_matches;            // quantas entradas da tabela casam com a build detectada
    int  table_entry;              // índice da entrada que casou (-1 = nenhuma)
    unsigned long long ms;
    char note[192];
};

// Preenche o relatório. Nunca falha de forma fatal: se nada for detectado, version fica "" e o
// chamador decide (a calibração estrutural não precisa da versão para funcionar).
int bd_detect(DWORD pid, const char* module, BdReport* out);

// Tabela de RVAs conhecidas por build (fallback explícito).
int bd_table_count(void);
const BdEntry* bd_table_get(int idx);
// index da entrada que casa com version/hash (-1)
int bd_table_find(const BdReport* r);