// mod_fs.cpp — filesystem sandboxado em C:\hv\rbx-fs (UNC: readfile/writefile/...).
// Politica: nenhuma escrita/leitura fora da raiz; '..', drive absoluto e UNC rejeitados.
#include "rbx_core.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

static const size_t MAX_FILE = 8u * 1024u * 1024u;  // 8 MiB por arquivo

// cria a raiz e todos os diretorios intermediarios do caminho ja validado
static void ensure_dirs(const char* full) {
    char tmp[MAX_PATH];
    strncpy_s(tmp, sizeof(tmp), full, _TRUNCATE);
    CreateDirectoryA(RBX_FS_ROOT, NULL);
    for (char* p = tmp + strlen(RBX_FS_ROOT) + 1; *p; p++) {
        if (*p == '\\') {
            *p = 0;
            CreateDirectoryA(tmp, NULL);
            *p = '\\';
        }
    }
}

// normaliza e valida o caminho relativo. retorna false se sair da raiz.
static bool safe_path(const char* in, char* out, size_t outsz) {
    if (!in || !*in) return false;
    if (strstr(in, "..")) return false;
    if (in[0] == '\\' || in[0] == '/') return false;
    if (strlen(in) > 1 && in[1] == ':') return false;
    if (strlen(in) + sizeof(RBX_FS_ROOT) + 2 > outsz) return false;

    _snprintf_s(out, outsz, _TRUNCATE, "%s\\%s", RBX_FS_ROOT, in);
    for (char* p = out; *p; p++) if (*p == '/') *p = '\\';
    ensure_dirs(out);
    return true;
}

static int l_readfile(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    char path[MAX_PATH];
    if (!safe_path(name, path, sizeof(path))) { lua_pushnil(L); lua_pushstring(L, "caminho invalido"); return 2; }

    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { lua_pushnil(L); lua_pushstring(L, "arquivo nao existe"); return 2; }
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > MAX_FILE) { CloseHandle(f); lua_pushnil(L); lua_pushstring(L, "arquivo grande demais"); return 2; }

    char* buf = (char*)malloc(sz + 1);
    if (!buf) { CloseHandle(f); lua_pushnil(L); lua_pushstring(L, "sem memoria"); return 2; }
    DWORD rd = 0;
    BOOL ok = ReadFile(f, buf, sz, &rd, NULL);
    CloseHandle(f);
    if (!ok) { free(buf); lua_pushnil(L); lua_pushstring(L, "falha de leitura"); return 2; }
    lua_pushlstring(L, buf, rd);
    free(buf);
    return 1;
}

static int write_impl(lua_State* L, bool append) {
    const char* name = luaL_checkstring(L, 1);
    size_t len = 0;
    const char* data = luaL_checklstring(L, 2, &len);
    char path[MAX_PATH];
    if (!safe_path(name, path, sizeof(path))) return RBX_ERR(L, "caminho invalido: %s", name);

    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, append ? OPEN_ALWAYS : CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return RBX_ERR(L, "nao foi possivel abrir %s (err=%lu)", name, GetLastError());
    DWORD wr = 0;
    if (append) SetFilePointer(f, 0, NULL, FILE_END);
    BOOL ok = WriteFile(f, data, (DWORD)len, &wr, NULL);
    CloseHandle(f);
    if (!ok) return RBX_ERR(L, "falha de escrita em %s (err=%lu)", name, GetLastError());
    lua_pushboolean(L, 1);
    return 1;
}
static int l_writefile(lua_State* L)  { return write_impl(L, false); }
static int l_appendfile(lua_State* L) { return write_impl(L, true); }

// v1.17: rename/move DENTRO do sandbox — e' o passo que torna o save_settings ATOMICO (o pedido: escrever
// em .tmp, fechar, e so' entao renomear com substituicao). MoveFileEx com MOVEFILE_REPLACE_EXISTING e'
// atomico no mesmo volume.
static int l_fs_move(lua_State* L) {
    const char* from = luaL_checkstring(L, 1);
    const char* to   = luaL_checkstring(L, 2);
    char pfrom[MAX_PATH], pto[MAX_PATH];
    if (!safe_path(from, pfrom, sizeof(pfrom))) return RBX_ERR(L, "fs_move: origem invalida: %s", from);
    if (!safe_path(to,   pto,   sizeof(pto)))   return RBX_ERR(L, "fs_move: destino invalido: %s", to);

    // v1.19: ATOMICIDADE TOTAL — (a) fsync do arquivo temporario, (b) lock exclusivo com
    // LOCKFILE_FAIL_IMMEDIATELY (se outro processo segura o arquivo, falha com erro CLARO em vez de
    // gravar por cima), (c) rename atomico, (d) fsync do destino.
    HANDLE h = CreateFileA(pfrom, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return RBX_ERR(L, "fs_move: origem nao abre (err=%lu) %s", GetLastError(), from);
    OVERLAPPED ov; memset(&ov, 0, sizeof(ov));
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        DWORD e = GetLastError();
        CloseHandle(h);
        if (e == ERROR_LOCK_VIOLATION) return RBX_ERR(L, "fs_move: arquivo TRAVADO por outro processo (%s) — save_settings recusado", from);
        return RBX_ERR(L, "fs_move: lock falhou (err=%lu) %s", e, from);
    }
    FlushFileBuffers(h);                                   // (a) dados do .tmp no disco antes do rename
    UnlockFile(h, 0, 0, 1, 0);
    CloseHandle(h);

    if (!MoveFileExA(pfrom, pto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return RBX_ERR(L, "fs_move falhou (err=%lu) %s -> %s", GetLastError(), from, to);
    }
    HANDLE hd = CreateFileA(pto, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hd != INVALID_HANDLE_VALUE) { FlushFileBuffers(hd); CloseHandle(hd); }   // (d) metadados do destino
    lua_pushboolean(L, 1);
    return 1;
}

static int l_isfile(lua_State* L) {
    char path[MAX_PATH];
    if (!safe_path(luaL_checkstring(L, 1), path, sizeof(path))) { lua_pushboolean(L, 0); return 1; }
    DWORD a = GetFileAttributesA(path);
    lua_pushboolean(L, a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY));
    return 1;
}

static int l_isfolder(lua_State* L) {
    char path[MAX_PATH];
    if (!safe_path(luaL_checkstring(L, 1), path, sizeof(path))) { lua_pushboolean(L, 0); return 1; }
    DWORD a = GetFileAttributesA(path);
    lua_pushboolean(L, a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY));
    return 1;
}

static int l_makefolder(lua_State* L) {
    char path[MAX_PATH];
    if (!safe_path(luaL_checkstring(L, 1), path, sizeof(path))) return RBX_ERR(L, "caminho invalido");
    CreateDirectoryA(path, NULL);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_delfile(lua_State* L) {
    char path[MAX_PATH];
    if (!safe_path(luaL_checkstring(L, 1), path, sizeof(path))) return RBX_ERR(L, "caminho invalido");
    lua_pushboolean(L, DeleteFileA(path) != 0);
    return 1;
}

static int l_delfolder(lua_State* L) {
    char path[MAX_PATH];
    if (!safe_path(luaL_checkstring(L, 1), path, sizeof(path))) return RBX_ERR(L, "caminho invalido");
    lua_pushboolean(L, RemoveDirectoryA(path) != 0);
    return 1;
}

static int l_listfiles(lua_State* L) {
    const char* in = luaL_checkstring(L, 1);
    char dir[MAX_PATH];
    if (!safe_path(in, dir, sizeof(dir))) return RBX_ERR(L, "caminho invalido");
    // A UNC exige que o retorno sirva em isfile/readfile: o sandbox RECUSA caminho absoluto,
    // entao devolvemos o caminho na forma logica do chamador ("pasta/arquivo").
    char logical[MAX_PATH];
    _snprintf_s(logical, sizeof(logical), _TRUNCATE, "%s", in);
    size_t ll = strlen(logical);
    while (ll > 0 && (logical[ll - 1] == '/' || logical[ll - 1] == '\\')) logical[--ll] = 0;
    for (char* p = logical; *p; p++) if (*p == '\\') *p = '/';
    lua_newtable(L);
    char pattern[MAX_PATH];
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 1;
    int i = 1;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char full[MAX_PATH];
        _snprintf_s(full, sizeof(full), _TRUNCATE, "%s/%s", logical, fd.cFileName);
        lua_pushinteger(L, i++);
        lua_pushstring(L, full);
        lua_settable(L, -3);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return 1;
}

// loadfile/dofile rodam dentro do sandbox (mesma politica de caminho)
static int l_loadfile(lua_State* L) {
    char path[MAX_PATH];
    if (!safe_path(luaL_checkstring(L, 1), path, sizeof(path))) return RBX_ERR(L, "caminho invalido");
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { lua_pushnil(L); lua_pushstring(L, "arquivo nao existe"); return 2; }
    DWORD sz = GetFileSize(f, NULL);
    char* buf = (char*)malloc(sz + 1);
    DWORD rd = 0;
    ReadFile(f, buf, sz, &rd, NULL);
    buf[rd] = 0;
    CloseHandle(f);
    // luau_load consome BYTECODE: fonte crua dava "bytecode version mismatch" em todo arquivo
    char* blob = NULL;
    size_t blen = 0;
    if (compile_source(buf, rd, &blob, &blen) != 0) {
        free(buf);
        lua_pushnil(L);
        lua_pushstring(L, "falha ao compilar");
        return 2;
    }
    int r = luau_load(L, path, blob, blen, 0);
    free(blob);
    free(buf);
    if (r != 0) { lua_pushnil(L); lua_insert(L, -2); return 2; }
    return 1;
}

static int l_dofile(lua_State* L) {
    int n = l_loadfile(L);
    if (n == 2) return (lua_error(L), 0);           // erro de carga
    lua_call(L, 0, LUA_MULTRET);
    return lua_gettop(L) - 1;                  // sem argumentos de entrada na pratica
}

void register_fs(lua_State* L) {
    lua_pushglobaltable(L);
    RBX_REG(L, "readfile",   l_readfile);
    RBX_REG(L, "writefile",  l_writefile);
    RBX_REG(L, "appendfile", l_appendfile);
    RBX_REG(L, "isfile",     l_isfile);
    RBX_REG(L, "isfolder",   l_isfolder);
    RBX_REG(L, "makefolder", l_makefolder);
    RBX_REG(L, "delfile",    l_delfile);
    RBX_REG(L, "delfolder",  l_delfolder);
    // hv1.fs_move(origem, destino) — rename atomico dentro do sandbox (v1.17)
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_pushcfunction(L, l_fs_move);
    lua_setfield(L, -2, "fs_move");
    lua_pop(L, 1);
    RBX_REG(L, "listfiles",  l_listfiles);
    RBX_REG(L, "loadfile",   l_loadfile);
    RBX_REG(L, "dofile",     l_dofile);
    lua_pop(L, 1);
}

} // namespace rbx