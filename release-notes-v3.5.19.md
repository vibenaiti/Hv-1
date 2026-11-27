# HV-2 v3.5.19 — VEH em código dinâmico (`--raw-veh`): controle PASS; cliente mata o armamento

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. VEH sem imagem (entrega)

`hv_dr --raw-veh` emite o handler como **código dinâmico** na página do alvo e registra com
`RtlAddVectoredExceptionHandler` chamado de dentro do detour. Sem PE, sem IAT, sem `LoadLibrary` —
o caminho 577 (ERROR_INVALID_IMAGE_HASH) deixa de existir.

```
MEASURE raw-veh: RtlAddVectoredExceptionHandler=0x7FFDB9C720A0
MEASURE raw-veh: handler=0x19BB04A0200 bytes=278
MEASURE stage=2 veh_token=0x19BAE92F970
```

## 2. Controle: PASS (3 execuções)

```
MEASURE observado_ms=31 hits=1 alvo_vivo=sim
MEASURE slot[0] dr=0 rcx=0xA1A1A1A1 rdx=0x7FF75F242B50 r8=0xC3C3 r9=0xD4D4 rip=0x7FF75F221030
MEASURE slot[0] head@rdx=5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A (ok=1)
DR=PASS
```

## 3. Filtro obrigatório (bug pego no cliente)

A 1ª versão aceitava qualquer `EXCEPTION_SINGLE_STEP`. No cliente apareceu um single-step **alheio**
(`rip=0x7FFD00330DDD`, fora dos VAs armados) e o slot gravou lixo (`rcx=0xFCFF0F47`). Agora o handler
compara `Rip == Dr[idx]` (245 → 278 B) e devolve `CONTINUE_SEARCH` para o que não é dele.

## 4. O cliente mata o ARMAMENTO (medido e isolado)

| execução | alvos | threads | hits | morte |
|---|---|---|---|---|
| 1 | 4 do loader | 122 | 1 (falso-positivo) | ~750 ms |
| 2 (com filtro) | 4 do loader | 126 | 0 | **625 ms** |
| 3 (controle do controle) | `0x1000` (nunca executa) | 100 | **0** | **281 ms** |

A execução 3 decide: sem hit nenhum o processo morre em 281 ms → a morte vem do **ato de armar**
`Dr0..Dr3`/`Dr7` nas threads, não do handler nem de um disparo. Hardware breakpoint é detectável pela
proteção; a rota está fechada nesse cliente.

## 5. Refutações desta rodada

- **`NtSetInformationProcess(ProcessMitigationPolicy)`**: `SetProcessMitigationPolicy` não recebe
  handle → impossível aplicar a outro processo; classe 52 no cliente devolveu `0xC0000004` (3/3
  políticas) e a política já era `flags=0x0`. CIG/DynamicCode/CFG não são a causa do 577.
- **Manual mapping**: não implementado, e não é o caminho crítico — a entrega do handler já funciona
  (`--raw-veh` = mapa de código sem PE); o bloqueio é a detecção do armamento.

## 6. Artefato de verificação

`roblox/tool/verify-dr.sh` — build, controle com argumentos exatos, tentativa no cliente vivo,
`SetThreadContext` e checagem de hook não-vazado.
