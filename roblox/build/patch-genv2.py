import io
P = r"C:\Users\Administrator\work\hv-1\roblox\src\mod_env.cpp"
s = io.open(P, encoding="utf-8", newline="").read()

old = '''static int l_getgenv(lua_State* L) { lua_pushglobaltable(L); return 1; }
static int l_getrenv(lua_State* L) { lua_pushglobaltable(L); return 1; }'''

new = '''// getgenv/getrenv: a MESMA tabela global, mas chamavel. Os dois estilos que aparecem
// em script comercial funcionam: `getgenv().x = 1` (tabela) e `getgenv()` (funcao).
// Defeito real do 1.0: no painel getgenv era so' a tabela e `getgenv()` estourava
// "attempt to call a table value".
static int l_genv_call(lua_State* L) { lua_pushglobaltable(L); return 1; }

static int l_getgenv(lua_State* L) { lua_pushglobaltable(L); return 1; }
static int l_getrenv(lua_State* L) { lua_pushglobaltable(L); return 1; }

// instala __call na tabela global (idempotente)
static void install_global_call(lua_State* L) {
    lua_pushglobaltable(L);
    if (!lua_getmetatable(L, -1)) {
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setmetatable(L, -3);
    }
    lua_pushstring(L, "__call");
    lua_rawget(L, -2);
    int has = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (!has) RBX_REG(L, "__call", l_genv_call);
    lua_pop(L, 2);
}'''

assert old in s, "bloco getgenv original nao encontrado"
s = s.replace(old, new, 1)

old_reg = '''void register_env(lua_State* L) {
    lua_pushglobaltable(L);
    RBX_REG(L, "getgenv",         l_getgenv);
    RBX_REG(L, "getrenv",         l_getrenv);'''
new_reg = '''void register_env(lua_State* L) {
    install_global_call(L);
    lua_pushglobaltable(L);
    lua_pushglobaltable(L); lua_setglobal(L, "getgenv");   // tabela global + __call
    lua_pushglobaltable(L); lua_setglobal(L, "getrenv");'''
assert old_reg in s, "registro de getgenv nao encontrado"
s = s.replace(old_reg, new_reg, 1)

io.open(P, "w", encoding="utf-8", newline="").write(s)
print("mod_env: getgenv/getrenv = tabela global + __call")
