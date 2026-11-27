// mod_crypt.cpp — base64 proprio + sha256/md5/random via BCrypt (CNG).
// Nada de implementacao "de memoria": hash vem do provedor do SO, base64 tem teste vetorial no selftest.
#include "rbx_core.h"

#include <windows.h>
#include <bcrypt.h>
#include <string.h>
#include <stdio.h>

#include "lua.h"
#include "lualib.h"

#pragma comment(lib, "bcrypt.lib")

namespace rbx {

// ---------------- base64 ----------------
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_enc(const unsigned char* in, size_t n, char* out) {
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = in[i] << 16;
        if (i + 1 < n) v |= in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? B64[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// retorna tamanho decodificado ou (size_t)-1 em entrada invalida
static size_t b64_dec(const char* in, size_t n, unsigned char* out) {
    size_t o = 0;
    int quad[4], q = 0;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        if (c == '=') quad[q++] = -1;
        else {
            int v = b64_val(c);
            if (v < 0) return (size_t)-1;
            quad[q++] = v;
        }
        if (q == 4) {
            unsigned x = (unsigned)(((quad[0] < 0 ? 0 : quad[0]) << 18) |
                                    ((quad[1] < 0 ? 0 : quad[1]) << 12) |
                                    ((quad[2] < 0 ? 0 : quad[2]) << 6) |
                                     (quad[3] < 0 ? 0 : quad[3]));
            out[o++] = (unsigned char)((x >> 16) & 0xFF);
            if (quad[2] >= 0) out[o++] = (unsigned char)((x >> 8) & 0xFF);
            if (quad[3] >= 0) out[o++] = (unsigned char)(x & 0xFF);
            q = 0;
        }
    }
    return o;
}

static int l_b64encode(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    char* out = (char*)malloc((n / 3 + 1) * 4 + 4);
    if (!out) return RBX_ERR(L, "sem memoria");
    size_t o = b64_enc((const unsigned char*)s, n, out);
    lua_pushlstring(L, out, o);
    free(out);
    return 1;
}

static int l_b64decode(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    unsigned char* out = (unsigned char*)malloc(n + 4);
    if (!out) return RBX_ERR(L, "sem memoria");
    size_t o = b64_dec(s, n, out);
    if (o == (size_t)-1) { free(out); return RBX_ERR(L, "base64 invalido"); }
    lua_pushlstring(L, (const char*)out, o);
    free(out);
    return 1;
}

// ---------------- hash CNG ----------------
static bool cng_hash(LPCWSTR alg, const void* data, size_t n, unsigned char* out, ULONG outlen) {
    BCRYPT_ALG_HANDLE hAlg = NULL;
    BCRYPT_HASH_HANDLE hHash = NULL;
    DWORD objLen = 0, got = 0;
    bool ok = false;
    unsigned char* obj = NULL;

    if (BCryptOpenAlgorithmProvider(&hAlg, alg, NULL, 0) < 0) return false;
    if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof(objLen), &got, 0) < 0) goto done;
    obj = (unsigned char*)malloc(objLen);
    if (!obj) goto done;
    if (BCryptCreateHash(hAlg, &hHash, obj, objLen, NULL, 0, 0) < 0) goto done;
    if (BCryptHashData(hHash, (PUCHAR)data, (ULONG)n, 0) < 0) goto done;
    if (BCryptFinishHash(hHash, out, outlen, 0) < 0) goto done;
    ok = true;
done:
    if (hHash) BCryptDestroyHash(hHash);
    if (hAlg)  BCryptCloseAlgorithmProvider(hAlg, 0);
    free(obj);
    return ok;
}

static void push_hex(lua_State* L, const unsigned char* b, ULONG n) {
    char hex[130];
    for (ULONG i = 0; i < n && i < 64; i++) _snprintf_s(hex + i * 2, sizeof(hex) - i * 2, _TRUNCATE, "%02x", b[i]);
    hex[n * 2 < sizeof(hex) ? n * 2 : sizeof(hex) - 1] = 0;
    lua_pushstring(L, hex);
}

static int l_sha256(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    unsigned char h[32];
    if (!cng_hash(BCRYPT_SHA256_ALGORITHM, s, n, h, sizeof(h))) return RBX_ERR(L, "sha256 falhou");
    push_hex(L, h, sizeof(h));
    return 1;
}

static int l_md5(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    unsigned char h[16];
    if (!cng_hash(BCRYPT_MD5_ALGORITHM, s, n, h, sizeof(h))) return RBX_ERR(L, "md5 falhou");
    push_hex(L, h, sizeof(h));
    return 1;
}

// UNC: generatebytes devolve os bytes em BASE64 (o checker decodifica o retorno)
static int l_generatebytes(lua_State* L) {
    int n = (int)luaL_checkinteger(L, 1);
    if (n <= 0 || n > 4096) return RBX_ERR(L, "tamanho invalido (1..4096)");
    unsigned char* buf = (unsigned char*)malloc((size_t)n);
    if (!buf) return RBX_ERR(L, "sem memoria");
    if (BCryptGenRandom(NULL, buf, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        free(buf);
        return RBX_ERR(L, "BCryptGenRandom falhou");
    }
    char* out = (char*)malloc((size_t)((n / 3 + 1) * 4 + 4));
    if (!out) { free(buf); return RBX_ERR(L, "sem memoria"); }
    size_t o = b64_enc(buf, (size_t)n, out);
    lua_pushlstring(L, out, o);
    free(out);
    free(buf);
    return 1;
}

// crypt.generatekey() -> chave aleatoria de 32 bytes em base64 (UNC)
static int l_generatekey(lua_State* L) {
    unsigned char buf[32];
    if (BCryptGenRandom(NULL, buf, sizeof(buf), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return RBX_ERR(L, "BCryptGenRandom falhou");
    char out[64];
    size_t o = b64_enc(buf, sizeof(buf), out);
    lua_pushlstring(L, out, o);
    return 1;
}

void register_crypt(lua_State* L) {
    lua_newtable(L);
    RBX_REG(L, "base64encode", l_b64encode);
    RBX_REG(L, "base64decode", l_b64decode);
    RBX_REG(L, "base64_encode", l_b64encode);
    RBX_REG(L, "base64_decode", l_b64decode);
    RBX_REG(L, "hash",         l_sha256);
    RBX_REG(L, "sha256",       l_sha256);
    RBX_REG(L, "md5",          l_md5);
    RBX_REG(L, "generatebytes", l_generatebytes);
    RBX_REG(L, "generatekey",   l_generatekey);
    lua_newtable(L);                       // crypt.base64.{encode,decode} (forma do Wave)
    RBX_REG(L, "encode", l_b64encode);
    RBX_REG(L, "decode", l_b64decode);
    lua_setfield(L, -2, "base64");
    lua_setglobal(L, "crypt");

    lua_pushglobaltable(L);
    RBX_REG(L, "base64encode", l_b64encode);
    RBX_REG(L, "base64decode", l_b64decode);
    RBX_REG(L, "base64_encode", l_b64encode);   // nome da UNC
    RBX_REG(L, "base64_decode", l_b64decode);
    lua_pop(L, 1);

    lua_newtable(L);                       // base64.{encode,decode} (forma do Wave)
    RBX_REG(L, "encode", l_b64encode);
    RBX_REG(L, "decode", l_b64decode);
    lua_setglobal(L, "base64");
}

} // namespace rbx