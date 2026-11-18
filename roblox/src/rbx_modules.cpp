// rbx_modules.cpp — manifesto de modulos + registro + tabela de status.
// O manifesto e' a fonte unica de verdade sobre o que existe, o que e' parcial
// e o que e' impossivel neste desenho (fora de processo). docs/MODULES.md espelha isto.
#include "rbx_modules.h"
#include "rbx_instance.h"

#include <string.h>
#include <stdio.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

// ---------------- listas de funcoes ----------------
static const char* F_FS[] = {
    "readfile", "writefile", "appendfile", "isfile", "isfolder", "makefolder",
    "delfile", "delfolder", "listfiles", "loadfile", "dofile", NULL
};
static const char* F_CRYPT[] = {
    "crypt.base64encode", "crypt.base64decode", "crypt.hash", "crypt.sha256",
    "crypt.md5", "crypt.generatebytes", "crypt.generatekey", "crypt.base64.encode",
    "crypt.base64.decode", "crypt.base64_encode", "crypt.base64_decode",
    "base64encode", "base64decode", "base64.encode", "base64.decode",
    "base64_encode", "base64_decode", NULL
};
static const char* F_HTTP[] = {
    "request", "http_request", "httpget", "httppost", "http.Request", "http.request", "http.Get", NULL
};
static const char* F_ENV[] = {
    "getgenv", "getrenv", "getreg", "identifyexecutor", "getexecutorname",
    "typeof", "checkcaller", "islclosure", "iscclosure",
    "isexecutorclosure", "checkclosure", "isourclosure", "isscriptclosure", "cloneref",
    "loadstring", "load", "executescript", NULL
};
static const char* F_TASK[] = { "task.spawn", "task.delay", "task.defer", "task.wait", "task.cancel", NULL };
static const char* F_CONSOLE[] = {
    "rconsoleprint", "rconsoleinfo", "rconsolewarn", "rconsoleerr", "rconsoleclear",
    "consolecreate", "consoleshow", "consolehide", "rconsolehide", "rconsoledebug",
    "consoleclear", "consoledestroy", "rconsolecreate", "rconsoledestroy",
    "rconsolename", "rconsolesettitle", "consolesettitle", "consoleprint",
    "consoleinput", "rconsoleinput", "warn", NULL
};
static const char* F_INPUT[] = {
    "keypress", "keyrelease", "keyclick", "keydown", "keyup", "iskeydown", "mouse1click",
    "mouse1press", "mouse1release", "mouse2click", "mouse2press", "mouse2release",
    "mousemoveabs", "mousemoverel", "mousescroll", NULL
};
static const char* F_MISC[] = {
    "setclipboard", "getclipboard", "toclipboard", "writeclipboard", "write_clipboard",
    "messagebox", "hv_version", "queue_on_teleport", "queueonteleport", "printconsole",
    "get_thread_identity", "set_thread_identity", "getidentity", "setidentity",
    "getthreadcontext", "setthreadcontext", "setfpscap", "getfpscap", "isrbxactive",
    "isgameactive", "iswindowactive", "executor_status", NULL
};
static const char* F_DEBUG[] = {
    "debug.getupvalue", "debug.getupvalues", "debug.setupvalue", "debug.getinfo",
    "debug.getconstant", "debug.setconstant", "debug.getproto", "debug.getprotos",
    "debug.getstack", "debug.setstack", NULL
};
static const char* F_BIT[] = {
    "bit.tobit", "bit.bnot", "bit.band", "bit.bor", "bit.bxor", "bit.lshift",
    "bit.rshift", "bit.arshift", "bit.rol", "bit.ror", "bit.bswap", "bit.tohex", NULL
};
static const char* F_INST[] = {
    "game", "workspace", "Instance", "Vector2", "Vector3", "Color3",
    "FindFirstChild", "WaitForChild", "GetChildren", "IsA", "FindFirstChildOfClass", NULL
};
static const char* F_DRAWING[] = { "Drawing.new", "Drawing.Text", "Drawing.Square", "Drawing.Line", NULL };
static const char* F_SCRIPTS[] = { "getscripts", "getscriptbytecode", NULL };
static const char* F_CLOSURE[] = { "hookfunction", "newcclosure", "hookmetamethod", "getnamecallmethod", NULL };
static const char* F_META[] = { "getrawmetatable", "setreadonly", "hookmetamethod", NULL };
static const char* F_CONN[] = { "getconnections", "firesignal", "fireclickdetector", NULL };
static const char* F_WS[] = { "WebSocket.connect", NULL };
static const char* F_COMPILER[] = { "rbxcc downlevel", "rbxcc bundle", "rbxcc minify", NULL };
static const char* F_DEBUGGER[] = {
    "hv1.debugger.errors", "hv1.debugger.last", "hv1.debugger.count", "hv1.debugger.clear",
    "hv1.debugger.verbose", "hv1.debugger.chunk", "hv1.debugger.source_line",
    "hv1.debugger.maptest", "hv1.debugger.trace", NULL
};
static const char* F_COMPOSER[] = {
    "hv1.composer.from_json", "hv1.composer.load", "hv1.composer.load_file",
    "hv1.composer.primitives", "hv1.composer.version", NULL
};
static const char* F_PROFILER[] = {
    "hv1.profiler.report", "hv1.profiler.hud", "hv1.profiler.frame",
    "hv1.profiler.reset", "hv1.profiler.stress", NULL
};
static const char* F_INTEGRITY[] = {
    "hv1.integrity.status", "hv1.integrity.verify", NULL
};
static const char* F_SANDBOX[] = {
    "hv1.sandbox.run", "hv1.sandbox.load", "hv1.sandbox.status", NULL
};
static const char* F_TELEMETRY[] = {
    "hv1.telemetry.record", "hv1.telemetry.report", "hv1.telemetry.top",
    "hv1.telemetry.hud", "hv1.telemetry.reset", NULL
};
static const char* F_EDITOR[] = {
    "hv1.editor.default", "hv1.editor.add_node", "hv1.editor.connect", "hv1.editor.validate",
    "hv1.editor.render", "hv1.editor.to_composer_json", "hv1.editor.nodes", NULL
};
static const char* F_CLOUD[] = { "hv1.cloud.sync", NULL };
static const char* F_ANALYTICS[] = { "hv1.analytics.aggregate", "hv1.analytics.hud", NULL };
static const char* F_WAVEDBG[] = {
    "hv1.wavedbg.breakpoint", "hv1.wavedbg.clear", "hv1.wavedbg.rearm", "hv1.wavedbg.hit",
    "hv1.wavedbg.paused", "hv1.wavedbg.state", "hv1.wavedbg.resume", NULL
};
static const char* F_DOCS[] = {
    "hv1.docs.for_node", "hv1.docs.all", "hv1.docs.tooltip", NULL
};
static const char* F_UPDATE[] = { "hv1.update.check", "hv1.update.apply", "hv1.update.pending", NULL };
static const char* F_ADAPTER[] = {
    "hv1.run", "hv1.adapter.analyze", "hv1.modules.resolve", "hv1.services",
    NULL
};
static const char* F_BRIDGE[] = {
    "hv1.bridge.create_instance", "hv1.bridge.install_factory", "hv1.bridge.get_service",
    "hv1.bridge.set_cframe", "hv1.bridge.get_cframe", "hv1.bridge.set_target",
    "hv1.bridge.bind_target", "hv1.bridge.lock", "hv1.bridge.pump",
    "hv1.bridge.on", "hv1.bridge.fire", "hv1.bridge.stats",
    "hv1.bridge.pump_adaptive", "hv1.bridge.reconcile", "hv1.bridge.memory",
    "hv1.bridge.gc_collect", "hv1.bridge.rebind", NULL
};
static const char* F_WAVES[] = {
    "hv1.waves.run", "hv1.waves.tick", "hv1.waves.count", "hv1.waves.list",
    "hv1.waves.status", "hv1.waves.logs", "hv1.waves.pause", "hv1.waves.resume",
    "hv1.waves.stop", "hv1.waves.isolation",
    "hv1.msg.subscribe", "hv1.msg.publish", "hv1.msg.stats", NULL
};
static const char* F_MARKET[] = {
    "require", "hv1.marketplace.status", "hv1.marketplace.origin",
    "hv1.marketplace.root", "hv1.marketplace.clear", "hv1.marketplace.publish",
    "hv1.marketplace.versions", "hv1.marketplace.install", "hv1.marketplace.update", NULL
};

// ---------------- manifesto ----------------
static RbxModule g_modules[] = {
    { "filesystem", "UNC/filesystem", F_FS,      register_fs,      RBX_MOD_FULL,
      "sandbox em C:\\hv\\rbx-fs; 8 MiB por arquivo; '..'/drive/UNC recusados" },
    { "crypt",      "UNC/crypt",      F_CRYPT,   register_crypt,   RBX_MOD_FULL,
      "base64 proprio (vetor testado) + sha256/md5 via BCrypt; hmac nao exposto" },
    { "http",       "UNC/http",       F_HTTP,    register_http,    RBX_MOD_FULL,
      "WinHTTP; corpo max 8 MiB; sem proxy/SOCKS configuravel" },
    { "environment","UNC/env",        F_ENV,     register_env,     RBX_MOD_PARTIAL,
      "getreg devolve a VM do executor, nao o registro do cliente (exigiria in-process)" },
    { "task",       "scheduler",      F_TASK,    register_task,    RBX_MOD_FULL,
      "cooperativo; passo do scheduler roda no loop do host/UI (50 ms)" },
    { "console",    "UNC/console",    F_CONSOLE, register_console, RBX_MOD_FULL,
      "saida vai para o log do executor; nao abre console Win32 dedicado" },
    { "input",      "UNC/input",      F_INPUT,   register_input,   RBX_MOD_FULL,
      "SendInput por tecla (sem CreateProcess); exige janela do jogo em foco" },
    { "misc",       "UNC/misc",       F_MISC,    register_misc,    RBX_MOD_PARTIAL,
      "queue_on_teleport e setfpscap retornam false com motivo (sem gancho no cliente)" },
    { "debug",      "UNC/debug",      F_DEBUG,   register_debug,   RBX_MOD_PARTIAL,
      "upvalues da VM do executor; getconstants/getprotos ausentes na API C do Luau" },
    { "instances",  "game",           F_INST,    register_instance, RBX_MOD_PARTIAL,
      "leitura por offset, dono unico em mod_instance.cpp (UI e CLI host); Instance.new/GetObjects sao porta de falha nomeada" },
    { "drawing",    "UNC/drawing",    F_DRAWING, NULL,             RBX_MOD_PARTIAL,
      "overlay GDI; Text/Square/Line; Image/Circle/Quad/Triangle em v2.1" },
    { "scripts",    "UNC/scripts",    F_SCRIPTS, NULL,             RBX_MOD_PARTIAL,
      "DECLARADAS mas ainda nao registradas no runtime (pendente o walk de scripts); decompile ausente" },
    { "closure",    "UNC/closures",   F_CLOSURE, NULL,             RBX_MOD_ABSENT,
      "hookfunction/newcclosure exigem VM dentro do processo alvo" },
    { "metatable",  "UNC/metatable",  F_META,    NULL,             RBX_MOD_ABSENT,
      "getrawmetatable/setreadonly exigem manipulacao de TValue in-process" },
    { "connections","UNC/connections",F_CONN,    NULL,             RBX_MOD_ABSENT,
      "getconnections/firesignal exigem o heap de sinais do cliente" },
    { "websocket",  "UNC/websocket",  F_WS,      NULL,             RBX_MOD_ABSENT,
      "WebSocket nao implementado; http.request cobre o caso comum" },
    { "bit",        "lib/compat",     F_BIT,      register_bit,    RBX_MOD_FULL,
      "biblioteca bit estilo LuaJIT sobre uint32 (Luarmor e hubs antigos pedem)" },
    { "compiler",   "tool",           F_COMPILER, NULL,            RBX_MOD_FULL,
      "darklua 0.19.0 pinado: downlevel Luau -> Lua 5.1 e bundle de require('./x')" },
    // v1.1 (Wave IDE): as duas arestas que faltavam para o usuario depurar e consumir scripts
    { "debugger",   "wave-ide",       F_DEBUGGER, register_debugger, RBX_MOD_FULL,
      "pcall/xpcall interceptados (semantica intacta) + linha->fonte do chunk compilado com debugLevel=1; maptest prova a origem da linha" },
    { "marketplace","wave-hub",       F_MARKET,   register_market,   RBX_MOD_FULL,
      "require('hv1://marketplace/<nome>'): cache-first em C:\\hv\\marketplace, sha256 conferido (fail-closed), carga unica" },
    { "composer",   "wave-ide",       F_COMPOSER, register_composer, RBX_MOD_FULL,
      "JSON -> Luau autocontido (Core Runtime inlined): teleport/afk/mirror; primitiva desconhecida e' erro nomeado" },
    { "profiler",   "wave-ide",       F_PROFILER, register_profiler, RBX_MOD_FULL,
      "custo de CPU por hook (pcall/xpcall/require/heartbeat) com QPC; HV_CPU = cpu_ms por frame" },
    { "integrity",  "security",       F_INTEGRITY, register_integrity, RBX_MOD_FULL,
      "SHA256 do proprio binario x baseline da build; divergencia recusa a execucao (detecta tamper em DISCO, nao patch em memoria)" },
    { "sandbox",    "security",       F_SANDBOX, register_sandbox, RBX_MOD_FULL,
      "wave do usuario em lua_State separado, ambiente por lista de permissao; os/io/debug = SANDBOX_VIOLATION nomeada" },
    { "telemetry",  "insight",        F_TELEMETRY, register_telemetry, RBX_MOD_FULL,
      "uso por primitiva contado no ponto de execucao; HUD 'TELEMETRY: teleport=N, afk=N, mirror=N'" },
    { "editor",     "wave-ide",       F_EDITOR, register_editor, RBX_MOD_FULL,
      "grafo de nodes (teleport/afk/mirror) com validacao E_CYCLE/E_DANGLING_EDGE e export para o composer" },
    { "cloud",      "sync",           F_CLOUD,  register_platform, RBX_MOD_PARTIAL,
      "sync por DELTA com origin HTTP (manifesto + sha); sem auth/conta — o origin e' definido por quem opera" },
    { "analytics",  "insight",        F_ANALYTICS, register_platform, RBX_MOD_PARTIAL,
      "agrega 1 JSON por usuario/maquina; dashboard HTTP local em /analytics.json e /" },
    { "wavedbg",    "wave-ide",       F_WAVEDBG, register_wavedbg, RBX_MOD_FULL,
      "breakpoint por node: o Core Runtime para ANTES da primitiva, expoe o estado e o driver retoma (one-shot)" },
    { "adapter",    "compat",         F_ADAPTER, register_adapter, RBX_MOD_FULL,
      "pre-processador por AST (loadstring/require/GetService), interceptor de Core Runtime e modo parcial por flags" },
    { "update",     "self-healing",   F_UPDATE,  register_update, RBX_MOD_PARTIAL,
      "delta por chunk + sha do todo antes do swap; o swap acontece no proximo start (imagem mapeada)" },
    { "docs",       "insight",        F_DOCS,    register_docs,    RBX_MOD_FULL,
      "help contextual por primitiva (params/example/ajuda) - mesma fonte para painel, CLI e API" },
    // v1.9 (Ponte In-Process): ULTIMO de proposito — register_bridge instala o 2o tick hook e o
    // factory opt-in do `Instance.new`; a ordem garante que ele roda depois do mod_instance.
    { "bridge",     "in-process",     F_BRIDGE,  register_bridge,  RBX_MOD_PARTIAL,
      "factory com slot no heap do host, Service Router com cache, CFrame Bridge (12 floats + readback) e Event Bus; lado cliente depende do canal aberto (injecao em RobloxPlayerBeta medida como bloqueada)" },
    { "waves",      "orchestrator",   F_WAVES,   register_waves,   RBX_MOD_FULL,
      "multiplos waves simultaneos, cada um em lua_State PROPRIO (isolamento real; o Luau deste build nao tem setfenv/_ENV), co-rotina acordada pelo pump, Message Bus entre estados e lifecycle start/pause/resume/stop" },
};

static const int N_MODULES = (int)(sizeof(g_modules) / sizeof(g_modules[0]));

// ---------------- API ----------------
int module_count() { return N_MODULES; }

int func_count() {
    int n = 0;
    for (int i = 0; i < N_MODULES; i++)
        for (int j = 0; g_modules[i].funcs[j]; j++) n++;
    return n;
}

static const char* state_name(int s) {
    switch (s) {
        case RBX_MOD_FULL:    return "full";
        case RBX_MOD_PARTIAL: return "partial";
        default:              return "absent";
    }
}

static const char* PRELUDE =
    "-- prelude HV-2: extensoes de biblioteca que o Roblox adiciona ao Luau padrao\n"
    "if not string.split then\n"
    "  function string.split(s, sep)\n"
    "    local out, start = {}, 1\n"
    "    sep = sep or ','\n"
    "    while true do\n"
    "      local a, b = string.find(s, sep, start, true)\n"
    "      if not a then out[#out+1] = string.sub(s, start); break end\n"
    "      out[#out+1] = string.sub(s, start, a - 1)\n"
    "      start = b + 1\n"
    "    end\n"
    "    return out\n"
    "  end\n"
    "end\n"
    "if not string.trim then\n"
    "  function string.trim(s) return (string.gsub(s, '^%s*(.-)%s*$', '%1')) end\n"
    "end\n"
    "if not getgenv then getgenv = function() return _G end end\n";

void register_all(lua_State* L) {
    for (int i = 0; i < N_MODULES; i++) {
        if (g_modules[i].reg) g_modules[i].reg(L);
    }
    register_vector3(L);   // metatable RBX.Vector3 + global Vector3 (dono unico)
    register_color3(L);    // Color3.new/fromRGB/fromHSV (gap medido no sweep do corpus)
    register_aux_values(L);// Rect/UDim/UDim2 (gap medido: lib/windui.lua:38)
    // prelude roda por ultimo para nao sobrescrever nada dos modulos
    int r = check_source(L, PRELUDE, strlen(PRELUDE), "=prelude");
    if (r != 0) {
        const char* e = lua_tostring(L, -1);
        log("[mod] prelude falhou: %s", e ? e : "?");
        lua_pop(L, 1);
        return;
    }
    int rc = exec_source(L, PRELUDE, strlen(PRELUDE), "=prelude");
    if (rc != 0) {
        const char* e = lua_tostring(L, -1);
        log("[mod] prelude erro: %s", e ? e : "?");
        lua_pop(L, 1);
    }
}

void push_status(lua_State* L) {
    lua_newtable(L);
    for (int i = 0; i < N_MODULES; i++) {
        const RbxModule* m = &g_modules[i];
        lua_newtable(L);
        lua_pushstring(L, "category"); lua_pushstring(L, m->category);  lua_settable(L, -3);
        lua_pushstring(L, "state");    lua_pushstring(L, state_name(m->state)); lua_settable(L, -3);
        lua_pushstring(L, "note");     lua_pushstring(L, m->note);      lua_settable(L, -3);
        lua_pushstring(L, "funcs");
        lua_newtable(L);
        for (int j = 0; m->funcs[j]; j++) {
            lua_pushinteger(L, j + 1);
            lua_pushstring(L, m->funcs[j]);
            lua_settable(L, -3);
        }
        lua_settable(L, -3);
        lua_setfield(L, -2, m->name);
    }
}

} // namespace rbx