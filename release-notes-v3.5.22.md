# HV-2 v3.5.22 — LuaResolver calibrado (selftest@0x266A470) + call stub provado com valor previsto

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. `luau_resolver.cpp` — pattern scan com auto-teste

Varre a imagem viva e valida o scanner contra a AOB conhecida de `luaD_throw`:

```
resolver ok=1 base=0x7FF7E0950000 varridos=6.856.704 B selftest=ok@0x266A470
```

## 2. Censo: as assinaturas da diretiva não resolvem nada

```
lua_getglobal   hits=0      (não existe)
lua_pcall       hits=1075   (genérica)
luaL_loadstring hits=20     (ambígua)
```

Nenhuma única → `lua_exec_status = BLOCKED_PATTERN_AMBIGUOUS`. A vtable do `game` também não serve:
`*(game+0)` = `0x1033020008`, não é ponteiro de vtable (`vt_count=0`).

## 3. `call_stub.cpp` — Direct Call Stub, provado por previsão

```
stub=0x17F17C90100 bytes=95 target=0x7FF7E2FE04E0 (lea rax,[rdx+rcx]; ret)
hits=16 rax=0x3333   ← previsto 0x1111+0x2222
CALL2=PASS · cliente vivo
```

A máquina de chamada (stub RWX + gatilho no hook gravável + captura de RAX) funciona no cliente. O que
impede `ExecuteLuaSnippet` é **endereço**, não mecanismo.

## 4. Integração

`hv_dr --lua-scrape --game-obj <addr>` agora roda o resolver e emite no JSON
`luau_functions_resolved`, `stub_addresses`, `resolver{selftest_ok, scanned, vt_count, patterns[]}`;
`hv_dr --call2 <va> --arg1 --arg2` é o stub de chamada direta.
