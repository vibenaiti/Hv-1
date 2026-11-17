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

} // namespace rbx