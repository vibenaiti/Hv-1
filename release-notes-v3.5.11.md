# HV-2 v3.5.11 — P1.2b flash: instrumento calibrado, premissa de RVA refutada por dump

Data: 2026-11-15 · cliente `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1` · **sem mudanca de
compilacao dos tres binarios publicados** (host/ui/dll com os mesmos hashes da v3.5.10).

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. O que entrou

- `hv_b1 --inject-flash`: detour em `user32!PeekMessageW` que chama UM carregador com 5 argumentos na
  ordem da ABI x64 e publica o `eax` numa **secao compartilhada** mapeada tambem no alvo
  (`NtMapViewOfSection`), nao em memoria do alvo — para o resultado sobreviver a morte do processo.
- `hv_b1 --poll-fast`: le so' a secao (nenhum acesso ao alvo) e emite o JSON.
- `flashvictim.exe`: alvo de controle com `fake_luau_load` que devolve um codigo por argumento errado.
- `probe_wait.py`: espera 4/4 ancoras legiveis com laco interno de 50 ms.
- `run_flash_injection.sh`: pid -> `findstate.py` -> `probe_wait.py` -> injecao -> `flash_result.json`.
- `disasm_live.py`, `scan_xref.py`: desmonte e busca de referencia sobre a imagem VIVA.
- `build-flash.bat`: compila so' as duas sondas (o `build-probe.bat` completo reconstroi
  `mo-client.dll` e mudaria o hash publicado).

## 2. Calibracao (alvo de controle, pid 4668, 4 execucoes)

```
shm.remote_map status=0x0 size=4096 · hook stolen=15 · detour bytes=311
patch.write err=0 readback_equal=sim · poll rc=0 elapsed_ms=16
eax=0x0 -> FLASH=PASS cenario=A
alvo: L=0xC0FFEE size=3514 env=0 name=@hv1-flash  (todos os 5 argumentos chegaram)
negativo (--state 0x1234): eax=0xFFFFFFFF -> cenario=B
```

## 3. Cliente vivo: cenario C com causa medida

```
entry=0xDEADBEEF · exit=0x0 · ret=0x0 · ran=1 · poll rc=2 (alvo morreu) em 2750 ms
```

Dump do crashpad (`98e5276e-….dmp`, 31.750.512 B): `0xC0000005` em **RVA `0x2691C19`**,
`movzx r15d, byte [rdi]` com `rdi = [rdx+0x38] = 0`; `RCX` = o `lua_State` medido, `RDX` = o nosso
`chunkname`. A funcao le o 2o argumento como **struct** (`+0x18/+0x30/+0x38/+0x40/+0x48`), portanto
`0x2691BD0` **nao** e' `luau_load(L, chunkname, data, size, env)`. `rbx_offsets_luau.h` fica com a
afirmacao marcada como refutada (ver `roblox/docs/P1.2b-FLASH-2026-11-15.md` §5).

## 4. Medido de passagem

- `.text` do PE em disco com **entropia 8,0** (cifrado): analise estatica so' sobre a imagem viva.
- `scan_xref.py`: 76.132.352 B varridos, 1.593 regioes ilegiveis, 0 referencias a
  `bytecode version mismatch` (0x7419604) e a `RSB1` (0x68CD6B4).
- `probe_aux_scope` no pid 24856: padrao de byte baixo presente (`imul`=2, `mov r8b`=2, tabela=5) —
  decoder por PALAVRA, coerente com o cenario A da lei de encoding, ainda sem veredito de execucao.

## 5. Nao fechado

Veredito de `luau_load` (eax), guarda `luaD_rawrunprotected` na chamada, e veredito de AUX em
EXECUCAO (`lua_resume`) — proximo passo em `roblox/docs/P1.2b-FLASH-2026-11-15.md` §7 e §8.