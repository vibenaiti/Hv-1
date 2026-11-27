// call_stub.h — stub de chamada direta (CallStubGenerator) para o alvo, sem tocar no .text.
#pragma once
#include <windows.h>

// Chama `target(arg1, arg2)` DENTRO do processo, captura RAX e restaura o hook.
// O stub mora em pagina RWX nossa; o gatilho e' o hook em user32!PeekMessageW (CreateRemoteThread
// morre 0xC000071C neste cliente -- medido). Devolve 0 se houve chamada.
int run_call2(DWORD pid, unsigned long long target, unsigned long long a1, unsigned long long a2,
              const char* out_json, int seconds, const char* modname);