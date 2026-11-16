# v3.5.41 — Bait de aquecimento (medido), validação sintética com blob real e rede tratada como ambiente

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **60 pass, 0 fail**.

## Escopo

- **Novo `hv_compile.cpp` + `build-compile.bat`**: compila texto Luau para bytecode no formato do
  CLIENTE (ponte `rbx_compiler.cpp` + Luau release/745 + encoder de opcode).
- **Novo `luau_load_bridge.{h,cpp}`**: shim de 5 argumentos (30 bytes) na página RWX do motor +
  pipeline que carrega o blob, executa pelo dispatcher e confere o retorno, com disciplina de pilha
  (topo e slot restaurados, inclusive em falha).
- **Novo `luau_bait.{h,cpp}` + `roblox/tool/baits/vm_warm.lua`**: chunk de aquecimento por COBERTURA de
  caminhos (closures, aritmética int/float, tabela, string, metamétodos, pcall, coroutine, API) e
  medida de `.text` legível antes/depois.
- **`rcm_selftest`**: fixtures (`fake_luau_load5` que exige `env==0` e versão 0x0D; `fake_chunk42`) e
  modos `--bridge-drive`, `--bait-drive`.
- **`verify-prod.sh`**: 60 checagens.

## Medido — validação sintética offline (blob REAL, sem DataModel, sem rede)

```
hv_compile: COMPILE=OK fonte=10 B formato=client blob=41 B fnv1a=56089d80c4eabf76
            primeiros16=0D0300000122010000010200038C0000
bridge:     shim5 emitido (30 B) -> luau_load chamado=1 rax=0 (LUA_OK)
            topo 0x…1000 -> 0x…1010 (slot tt=7)  f_call(chunk) chamado=1 rax=0
            retorno tt=3 valor=42 esperado=42 pilha=restaurada   (62 ms)
```

O 5º argumento (`env`) é provado pela fixture: ela devolve 7 se `env != 0` e devolveu 0.

## Medido — a premissa do bait ("estável pelo resto da vida do processo")

Três calibrações seguidas **no mesmo processo** (cliente 0.746 vivo):

| # | .text legível | rawrun | Pfuncs CallS | f_call |
|---|---|---|---|---|
| 2 | 27.185.152 B (25,6%) | 0x5F8E3D0 | 0 | **0x0** |
| 3 | 26.923.008 B (25,3%) | 0x5F8E3D0 | 0 | **0x0** |

O legível **caiu 262.144 B** entre execuções e o candidato CallS desapareceu — páginas também deixam
de ser legíveis. Por isso o bait **sempre publica** `.text antes -> depois` e `RVA antes -> depois`;
aquecimento sem medida seria venda de fé.

## Rede: tratada como ambiente, não como bug

`scenario_handler` classifica `UNSTABLE_NETWORK` e o waiter espera com teto; a prova de semântica
migrou para **offline** (§ acima), que não depende de rede, lugar nem DataModel. Análise das duas
opções propostas (MITM com `.rbxl` e fabricação do DataModel na memória) está no doc P1.17 §3, com
tabela de risco: as duas atacam estruturas/canais que o anti-tamper observa (TLS pinning **não
medido**; factory de instâncias do engine), enquanto bait e validação offline ficam em risco baixo.

## Pontos fracos

Ver §4 do doc `roblox/docs/P1.17-bait-synthetic-bridge-2026-11-15.md`: o bait nunca rodou num cliente
Roblox (exige VM); a validação sintética usa a fixture como `luau_load` (o shim e a pilha estão
provados, a aceitação do blob pelo `luau_load` real não); o blob testado é trivial (`return 42`);
a oscilação de `.text` tem 3 amostras e não prova o mecanismo; o pinning TLS não foi medido;
`hv_compile` depende do objeto Luau pinado (a única checagem de versão é o byte 0x0D).

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

`hv_dr.exe`, `rcm_selftest.exe`, `state_scanner.exe` e `hv_compile.exe` desta rodada em
`release-notes-v3.5.41.sha256`.

## Artefatos

`roblox/tool/probes/hv_compile.cpp`, `luau_load_bridge.{h,cpp}`, `luau_bait.{h,cpp}`,
`roblox/tool/baits/vm_warm.lua`, `roblox/tool/probes/rcm_vmlua.{h,cpp}`, `rcm_selftest.cpp`,
`roblox/build/build-compile.bat`, `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.17-bait-synthetic-bridge-2026-11-15.md`.