// rbx_update.h — Auto-Update por delta (chunk) + integrity swap. Nucleo puro: sem Lua.
#pragma once
#include <stddef.h>
#include <string>

namespace rbx {

#define UP_MAX_CHUNKS 8192

struct UpdateManifest {
    char   version[32];
    char   sha[65];
    unsigned long long size;
    int    chunk_size;
    int    nchunks;
    char   chunk_sha[UP_MAX_CHUNKS][65];
};

struct UpdateCheck {
    char   version[32];
    char   expected_sha[65];
    char   local_sha[65];
    unsigned long long local_size;
    unsigned long long total_size;
    unsigned long long delta_bytes;
    int    chunks_changed;
    int    chunks_same;
    int    up_to_date;
    int    written;
    char   staged_path[600];
    char   origin[512];
    char   err[256];
};

int  update_manifest_fetch(const char* origin, UpdateManifest* m, char* err, size_t errcap);
// compara o binario local com o manifesto, baixa SO' os chunks divergentes, monta, verifica o sha do
// todo e grava <exe>.new. `log` recebe a linha UPDATE_OK / UPDATE_FAIL / SECURITY_VIOLATION.
int  update_check(const char* self_path, const char* origin, int dry_run, UpdateCheck* res, char* log, size_t logcap);
int  update_apply(const char* self_path, char* log, size_t logcap);   // <exe>.new -> <exe> (+ .old)
int  update_pending(const char* self_path, char* staged, size_t cap);
void update_cleanup_old(const char* self_path, char* log, size_t logcap);

} // namespace rbx