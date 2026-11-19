// lua_anchor_ctl.c — CONTROLE POSITIVO do detector de âncora Luau (v1.32 D3).
// Exporta dois símbolos com prefixo lua_ para que o probe vm_canary.py tenha como provar que
// ele DETECTA uma âncora quando ela existe. Sem isso, "0 de 113" é indistinguível de detector quebrado.
__declspec(dllexport) int lua_gettop(void* L) { (void)L; return 0; }
__declspec(dllexport) int lua_pcall(void* L, int n, int r, int e) { (void)L; (void)n; (void)r; (void)e; return 0; }
int __stdcall DllMainCRTStartup(void* h, unsigned long reason, void* r) { (void)h; (void)reason; (void)r; return 1; }