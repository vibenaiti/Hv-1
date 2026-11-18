// rbx_cloud.h — Wave Cloud (sync por delta). Sem dependencia de Lua.
#pragma once
#include <stddef.h>

namespace rbx {

struct CloudResult {
    int uploaded, downloaded, unchanged, failed;
    int manifest_ok;
    char err[256];
};

// Sincroniza <root> (dir local de waves .luau) com <origin> (HTTP, manifesto em manifest.json).
// Devolve 0 quando nao houve falha de transferencia. `logbuf` recebe a linha CLOUD_SYNC.
int cloud_sync(const char* root, const char* origin, CloudResult* res, char* logbuf, size_t logcap);

// v1.5: sync assincrono. 0 = iniciado | 1 = BUSY (um job ja' rodando) | 2 = sem thread.
int cloud_sync_async(const char* root, const char* origin);
int cloud_job_state();                                   // 0 idle | 1 running | 2 done
int cloud_job_snapshot(CloudResult* out, char* log, size_t logcap);

} // namespace rbx