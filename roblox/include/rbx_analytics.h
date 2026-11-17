// rbx_analytics.h — Wave Analytics (agregacao + dashboard HTTP). Sem dependencia de Lua.
#pragma once
#include <stddef.h>
#include <string>
#include <map>

namespace rbx {

struct AnAgg {
    int users;
    int waves;
    int files_seen;
    int files_bad;
    double cpu_sum;
    int cpu_samples;
    std::map<std::string, long long> prim;      // primitiva -> usos (soma)
    std::map<std::string, int> wave_users;      // wave -> em quantos usuarios aparece
};

struct AnServer;

// agrega todos os *.json de <dir> (um arquivo = um usuario/maquina). 0 = ok.
int  analytics_aggregate(const char* dir, AnAgg* a, char* err, size_t errcap);
std::string analytics_json(const AnAgg* a);
std::string analytics_html(const AnAgg* a, int port);
// sobe o servidor (port=0 escolhe livre). 1 = ok; devolve a porta efetiva em analytics_port().
int  analytics_serve(AnServer** out, int port, const std::string& html, const std::string& json);
int  analytics_port(const AnServer* s);

} // namespace rbx