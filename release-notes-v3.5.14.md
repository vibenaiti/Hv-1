# HV-2 v3.5.14 — SNOOP: instrumento validado (1796 capturas) e hook inline no cliente refutado por proteção de página

Data: 2026-11-15 · cliente `version-4ea8e85481e34f46` (pid 25540) · repo `vibenaiti/Hv-1` · **sem
mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. `callee_abi.py` v2 — o defeito que escondia os prólogos

O script lia `image_base + rva` (endereço de desmonte) em vez do VA real → **todos** os `head16`
saíam vazios. Corrigido. Agora emite RVA, VA, 16 bytes em hex+ASCII, marcas de ABI reconhecidas por
padrão de bytes e contagem de dereferência por registrador de argumento. Medido no pid 25540:
`lidos=1792 B · call_sites=11`, com `head16` de cada callee (ver
`roblox/docs/P1.2b-SNOOP-2026-11-15.md` §1).

## 2. `hv_snoop.exe` — hook espião pass-through (novo)

Detour de **103 B** por sítio, sem dereferenciar nada dentro do alvo; trampolim com bytes roubados
(`hde64`, ≥14 B, recusa RIP-relativo); captura `rcx/rdx/r8/r9/rax/ret_addr` em seção compartilhada.

Self-test em sítio quente:

```
hv_snoop.exe 25540 --peek --pump --seconds 3
stolen=15 detour=103 patch_write=ok  observado_ms=3063 hits=1796/1820  alvo_vivo=sim
rcx=0x2AF3FFFBC0 rdx=0x0 r8=0x100 r9=0x3FF ret=0x7FF7E1086CC3 (rva 0x736CC3)  unhooked=1/1
SNOOP=PASS
```

## 3. Alvos pedidos: bloqueio medido, não falha de implementação

```
site[0] 0x2664200 prologo RIP-relativo: pulado · vprotect site[1..4] err=87 · installed=0/5
```

Medição direta nos 6 alvos (0x2664200, 0x2665690, 0x26A0350, 0x43752B0, 0x5FED7F0, 0x26A9DB8):
`PAGE_EXECUTE_READ` + `MEM_MAPPED`, `VirtualProtectEx(RWX)` → **87** (ERROR_INVALID_PARAMETER),
`WriteProcessMemory` (gravando o MESMO byte) → **998** (ERROR_NOACCESS). **O código do cliente não é
gravável nem protegivível de fora** — por isso o projeto hooka `user32`.

## 4. `0x26A9DB8`: é a junção, não o laço

`add r15,-8 ; lea rcx,[tabela] ; call 0x26904E0 ; movzx eax,[rax] ; jmp 0x26A9B00`. O escopo do laço
está no destino do `jmp` (0x26A9B00), não aqui.

## 5. Caminho viável medido

`SetThreadContext` funciona em **6/6** threads do cliente → breakpoint de hardware (`DR0..DR3`/`DR7`)
alcança código não gravável. Falta o handler in-process (`RtlAddVectoredExceptionHandler`), cuja
execução só é possível hoje pelo hook em `user32!PeekMessageW`. Não implementado nesta rodada.