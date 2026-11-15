# HV-2 v3.5.21 — `hv_dr --lua-scrape`: scraping sem DR e sem imagem; `game_object_addr` resolvido

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. Novo modo

`hv_dr --lua-scrape`: não arma DR (§8: DR mata o cliente), não carrega imagem (§6: 577) e usa o único
ponto gravável (`user32!PeekMessageW`). Captura RSP, varre a pilha em blocos alinhados à página e
valida com os offsets MEDIDOS — `ls_global=0x60`, `gs_mainthread=0x1e0`, `lg_delta=0x90`, `gt@0x78`.

```
CONTROLE (drvictim):  hits=3  rsp=0x97FAFF688  scraped=2424 B  ret_addrs=7   lua_state=0
CLIENTE  (18144):     hits=9  rsp=0x37527FF9B8 scraped=1608 B  ret_addrs=19  lua_state=0  vivo
```

## 2. `game_object_addr`

`stack_scan.py --game` (novo) lê `gt = *(L+0x78)` e busca a chave `"game"`:

```
game_object_addr = 0x177073DA1D0 (tt=8, userdata/TObject)
```

## 3. Defeitos meus corrigidos (por medição)

1. `memcpy` do endereço remoto → **segfault do hv_dr**; agora `ReadProcessMemory`.
2. RSP somado `0x40` (8 pushes do snoop) em vez de `0x30` (6 pushes deste detour).
3. Leitura de 4 KB cruzando página de guarda voltava 0 B; agora alinhada.

## 4. Não fecha

Execução Lua: `luaL_loadstring`/`lua_pcall`/`luau_load` **sem RVA** e a export table do cliente tem 2
exports (nenhum `lua*`). `lua_exec_status` = `BLOCKED_NO_RVA`. A pilha do pump **não** contém a L
(1608 B, 19 ret_addrs, 0 candidatos); o caminho que entrega a `lua_State` continua sendo o
`findstate.py` (T1..T5).
