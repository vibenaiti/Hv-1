// rbx_bridge_events.inc — v1.58: EVENTOS em objetos host-side (incluido DENTRO de rbx_bridge.cpp).
//
// Medido (2026-11-21, cliente real pid 20060): com o factory host-side ligado, o bundle do dono criou
// ScreenGui/Frame/ContentContainer/ResizeHandle no heap do host e morreu em
//   `owner_main:1017: attempt to index nil with 'Connect'`  (dragZone.InputBegan:Connect)
// porque `InputBegan` num objeto da Ponte era nil. Este bloco da' a TODO objeto da Ponte o conjunto de
// eventos que a biblioteca usa, com Connect/Once/Disconnect + disparo por `hv1.bridge.fire_event`.
//
// Limite declarado: os eventos existem e disparam ONDE alguem os dispara (o pump de input do overlay ainda
// nao existe). `Wait` nao e' implementado (sem dispatcher bloqueante) e falha com erro nomeado.

#define BR_MAX_HANDLERS 512
struct BrHandler { uint64_t key; char ev[28]; char fname[28]; int ref; };
static BrHandler g_h[BR_MAX_HANDLERS];
static int g_nh = 0;
static unsigned long g_ev_fired = 0, g_ev_calls = 0, g_ev_errors = 0;

static const char* BR_EVENTS[] = {
    "InputBegan", "InputChanged", "InputEnded",
    "MouseButton1Click", "MouseButton1Down", "MouseButton1Up",
    "MouseButton2Click", "MouseEnter", "MouseLeave", "Activated",
    "Changed", "AncestryChanged", "Destroying", "DescendantAdded", "DescendantRemoving",
    "TextChanged", "Focused", "FocusLost", "ValueChanged",
    "Touched", "TouchEnded", "ChildAdded", "ChildRemoved",
    "PlayerAdded", "PlayerRemoving", "CharacterAdded", "Died",
    "Heartbeat", "RenderStepped", "Stepped", "Completed", "Play",
    "MessageOut", "MessageIn", "OnEvent", "OnServerEvent", "OnClientEvent", "OnClientInvoke",
    "Triggered", "StateChanged", "Stopped", "Ended", "Loaded", "LoadFailed", "PromptButtonHoldBegan",
    0
};

static int br_ev_supported(const char* k) {
    for (int i = 0; BR_EVENTS[i]; i++) if (!strcmp(k, BR_EVENTS[i])) return 1;
    return 0;
}

struct BrSignal { uint64_t key; char ev[28]; };

// v1.58: chave canonica de evento — VA para objeto VIVO (RBX.Instance), remote_ref (ou id sintetico) para
// objeto do heap do host. Sem isto o mesmo handler nao casava entre as duas familias.
static uint64_t br_key_of(lua_State* S, int i) {
    if (is_meta(S, i, "RBX.Instance")) return instance_va(S, i);
    if (is_meta(S, i, "RBX.BridgeInst")) {
        BrProxy* p = toprox(S, i);
        BrSlot* s = slotof(p->idx);
        if (s) return s->remote_ref ? s->remote_ref : (0x8000000000000000ULL | (uint64_t)p->idx);
    }
    return 0;
}
struct BrConn   { int hidx; };

static int br_conn_disconnect(lua_State* S) {
    BrConn* c = (BrConn*)luaL_checkudata(S, 1, "RBX.BridgeConn");
    if (c->hidx >= 0 && c->hidx < g_nh && g_h[c->hidx].ref != LUA_NOREF) {
        lua_unref(S, g_h[c->hidx].ref);
        g_h[c->hidx].ref = LUA_NOREF;
        lua_pushboolean(S, 1);
    } else {
        lua_pushboolean(S, 0);
    }
    return 1;
}

static int conn_index(lua_State* S) {
    BrConn* c = (BrConn*)luaL_checkudata(S, 1, "RBX.BridgeConn");
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "Disconnect") || !strcmp(k, "disconnect")) { lua_pushcfunction(S, br_conn_disconnect); return 1; }
    if (!strcmp(k, "Connected")) {
        lua_pushboolean(S, c->hidx >= 0 && c->hidx < g_nh && g_h[c->hidx].ref != LUA_NOREF);
        return 1;
    }
    lua_pushnil(S);
    return 1;
}

static int br_sig_connect(lua_State* S, int once) {
    BrSignal* sg = (BrSignal*)luaL_checkudata(S, 1, "RBX.BridgeSignal");
    luaL_checktype(S, 2, LUA_TFUNCTION);
    int idx = -1;
    for (int i = 0; i < g_nh; i++)
        if (g_h[i].key == sg->key && !strcmp(g_h[i].ev, sg->ev) && g_h[i].ref == LUA_NOREF) { idx = i; break; }
    if (idx < 0) {
        if (g_nh >= BR_MAX_HANDLERS) {
            lua_pushnil(S);
            lua_pushstring(S, "BRIDGE_HANDLER_LIMIT");
            return 2;
        }
        idx = g_nh++;
        g_h[idx].key = sg->key;
        strncpy_s(g_h[idx].ev, sizeof(g_h[idx].ev), sg->ev, _TRUNCATE);
    }
    lua_pushvalue(S, 2);
    g_h[idx].ref = lua_ref(S, -1);   // Luau: lua_ref(L, idx) consome e devolve o ref
    // `once` fica marcado no metodo: mesmo slot, nome com prefixo '!' nao e' necessario — guardamos no bool
    if (once) g_h[idx].fname[0] = '1'; else g_h[idx].fname[0] = '0';
    BrConn* c = (BrConn*)lua_newuserdata(S, sizeof(BrConn));
    c->hidx = idx;
    luaL_getmetatable(S, "RBX.BridgeConn");
    lua_setmetatable(S, -2);
    g_ev_calls++;
    g_sig_connects++;   // v1.58: mesma contagem do dispatcher (o gate v1.16 le sig_connects)
    return 1;
}

static int sig_connect(lua_State* S) { return br_sig_connect(S, 0); }
static int sig_once(lua_State* S)    { return br_sig_connect(S, 1); }

static int sig_wait(lua_State* S) {
    return (luaL_error(S, "BRIDGE_EVENT_WAIT_SEM_DISPATCHER: use :Connect (o pump de input ainda nao existe)"), 0);
}

static int sig_index(lua_State* S) {
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "Connect")) { lua_pushcfunction(S, sig_connect); return 1; }
    if (!strcmp(k, "Once"))    { lua_pushcfunction(S, sig_once);    return 1; }
    if (!strcmp(k, "Wait"))    { lua_pushcfunction(S, sig_wait);    return 1; }
    if (!strcmp(k, "__type")) { lua_pushstring(S, "RBXScriptSignal"); return 1; }
    if (!strcmp(k, "__va"))   { BrSignal* sg2 = (BrSignal*)luaL_checkudata(S, 1, "RBX.BridgeSignal"); lua_pushnumber(S, (lua_Number)sg2->key); return 1; }
    if (!strcmp(k, "EventName")) {
        BrSignal* sg = (BrSignal*)luaL_checkudata(S, 1, "RBX.BridgeSignal");
        lua_pushstring(S, sg->ev);
        return 1;
    }
    lua_pushnil(S);
    return 1;
}

// inst:GetPropertyChangedSignal("Text") -> sinal "Changed:Text" (mesma tabela de handlers)
static int br_getpropchanged(lua_State* S) {
    BrProxy* p = toprox(S, 1);
    const char* prop = luaL_checkstring(S, 2);
    char ev[64];
    snprintf(ev, sizeof(ev), "Changed:%s", prop);
    BrSignal* sg = (BrSignal*)lua_newuserdata(S, sizeof(BrSignal));
    sg->key = br_key_of(S, 1);
    strncpy_s(sg->ev, sizeof(sg->ev), ev, _TRUNCATE);
    luaL_getmetatable(S, "RBX.BridgeSignal");
    lua_setmetatable(S, -2);
    return 1;
}

// ---- v1.58: metodos que o projeto do dono usa e a Ponte nao tinha ----
// WaitForChild: no host nao ha scheduler, entao o poll e CURTO (default 0,2 s) e o objeto irmao ja esta
// parentado quando o script procura. Timeout maior existe, mas bloqueia a thread do host — declarado.
static int br_waitforchild(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    const char* want = luaL_checkstring(S, 2);
    double timeout = luaL_optnumber(S, 3, 0.2);
    if (!s) { lua_pushnil(S); return 1; }
    ULONGLONG t0 = GetTickCount64();
    for (;;) {
        if (s->cache_dirty) br_cache_rebuild(s);
        for (int i = 0; i < s->ncache; i++) {
            BrSlot* c = slotof(s->cache[i]);
            if (!c) continue;
            if (!_stricmp(c->name, want) || !_stricmp(c->cls, want)) return br_push(S, s->cache[i]);
        }
        for (int i = 0; i < g_nslot; i++) {
            BrSlot* c = &g_slot[i];
            if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
            if (!_stricmp(c->name, want) || !_stricmp(c->cls, want)) return br_push(S, i + 1);
        }
        if ((double)(GetTickCount64() - t0) > timeout * 1000.0) break;
        Sleep(1);
    }
    lua_pushnil(S);
    return 1;
}
static int br_findchildofclass(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    const char* want = luaL_checkstring(S, 2);
    if (!s) { lua_pushnil(S); return 1; }
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* c = &g_slot[i];
        if (c->magic != BR_MAGIC || c->parent_ref != s->remote_ref) continue;
        if (!_stricmp(c->cls, want)) return br_push(S, i + 1);
    }
    lua_pushnil(S);
    return 1;
}
static void br_collect_desc(lua_State* S, uint64_t pref, int depth) {
    if (depth > 8) return;
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* c = &g_slot[i];
        if (c->magic != BR_MAGIC || c->parent_ref != pref) continue;
        br_push(S, i + 1);
        lua_rawseti(S, -2, (int)lua_objlen(S, -2) + 1);
        br_collect_desc(S, c->remote_ref, depth + 1);
    }
}
static int br_getdescendants(lua_State* S) {
    BrSlot* s = slotof(toprox(S, 1)->idx);
    lua_newtable(S);
    if (s) br_collect_desc(S, s->remote_ref, 0);
    return 1;
}

// hv1.bridge.slots() -> tabela por slot {idx, class, name, parent_ref, remote_ref, is_ui} (inventario
// AUTORITATIVO do heap do host; a arvore do PlayerGui REAL mistura o que o jogo ja tinha).
static int l_br_slots(lua_State* S) {
    lua_newtable(S);
    int n = 1;
    for (int i = 0; i < g_nslot; i++) {
        BrSlot* s = &g_slot[i];
        if (s->magic != BR_MAGIC) continue;
        lua_newtable(S);
        lua_pushinteger(S, i + 1);            lua_setfield(S, -2, "idx");
        lua_pushstring(S, s->cls);            lua_setfield(S, -2, "class");
        lua_pushstring(S, s->name);           lua_setfield(S, -2, "name");
        lua_pushnumber(S, (lua_Number)s->parent_ref);  lua_setfield(S, -2, "parent_ref");
        lua_pushnumber(S, (lua_Number)s->remote_ref);  lua_setfield(S, -2, "remote_ref");
        lua_pushboolean(S, s->is_ui != 0);    lua_setfield(S, -2, "is_ui");
        lua_rawseti(S, -2, n++);
    }
    return 1;
}

// usado pelo br_index: devolve o objeto de sinal para (slot, evento) ou 0 se o nome nao e' evento.
bool bridge_event_signal(lua_State* S, uint64_t key, const char* k) {
    if (!br_ev_supported(k)) return false;
    BrSignal* sg = (BrSignal*)lua_newuserdata(S, sizeof(BrSignal));
    sg->key = key;
    strncpy_s(sg->ev, sizeof(sg->ev), k, _TRUNCATE);
    luaL_getmetatable(S, "RBX.BridgeSignal");
    lua_setmetatable(S, -2);
    return true;
}

// hv1.bridge.fire_event(inst, "InputBegan", arg) -> n_handlers_chamados
static int l_br_fire_event(lua_State* S) {
    uint64_t key = br_key_of(S, 1);
    if (!key) { lua_pushinteger(S, 0); return 1; }
    const char* ev = luaL_checkstring(S, 2);
    int nargs = lua_gettop(S) - 2;
    int called = 0;
    for (int i = 0; i < g_nh; i++) {
        if (g_h[i].key != key || g_h[i].ref == LUA_NOREF || strcmp(g_h[i].ev, ev)) continue;
        int fnref = g_h[i].ref;
        int once = g_h[i].fname[0] == '1';
        lua_getref(S, fnref);
        for (int a = 0; a < nargs; a++) lua_pushvalue(S, 3 + a);
        if (lua_pcall(S, nargs, 0, 0) != 0) { g_ev_errors++; lua_pop(S, 1); }
        else called++;
        if (once) { lua_unref(S, fnref); g_h[i].ref = LUA_NOREF; }
    }
    g_ev_fired++;
    lua_pushinteger(S, called);
    return 1;
}

static int l_br_events_stats(lua_State* S) {
    int active = 0;
    for (int i = 0; i < g_nh; i++) if (g_h[i].ref != LUA_NOREF) active++;
    lua_newtable(S);
    lua_pushinteger(S, g_nh);        lua_setfield(S, -2, "slots_com_handler");
    lua_pushinteger(S, active);      lua_setfield(S, -2, "handlers_ativos");
    lua_pushinteger(S, (lua_Integer)g_ev_fired);  lua_setfield(S, -2, "disparos");
    lua_pushinteger(S, (lua_Integer)g_ev_calls);  lua_setfield(S, -2, "conexoes");
    lua_pushinteger(S, (lua_Integer)g_ev_errors); lua_setfield(S, -2, "erros_no_handler");
    return 1;
}