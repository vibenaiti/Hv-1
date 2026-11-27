# HV-2 v3.2.1 — build determinístico (`/Brepro`) e hashes reproduzíveis

Data: 2026-11-14 · **Corrigido na v3.2.2: os hashes desta nota estavam errados
(a build nao rodava por caminho relativo); a build passou a imprimir o proprio hash.** · máquina `SecHex-T0LZZT1` · repo `vibenaiti/Hv-1`

## Por que existe

A verificação da v3.2.0 reprovou uma checagem real: **o hash do `mo-rbx-host.exe` nas notas não
reproduzia**. Duas builds seguidas do mesmo fonte davam hashes diferentes:

```
build 1: 0a33f9618b606847217cb9b312392a3ced1cecc0858a8fa9f2b833c9e6dd7957
build 2: 0455a7575bc1fd5bdaba44a2397b915045f32ab42d097f647c708ef348df9881
```

Causa: `cl.exe` grava timestamp no cabeçalho PE (o `build-*.bat` usava `/nologo /O2 /MT /EHSC` sem
`/Brepro`). Consequência prática: hash de binário não é auditável — qualquer release anterior pode
ter um hash que nunca mais se repete.

## O que mudou

`/Brepro` adicionado ao `cl.exe` em `roblox/build/build-host.bat` e `roblox/build/build-ui.bat`.

## Validado (execução real)

```
host  build 1 -> 0455a7575bc1fd5bdaba44a2397b915045f32ab42d097f647c708ef348df9881
host  build 2 -> 0455a7575bc1fd5bdaba44a2397b915045f32ab42d097f647c708ef348df9881   (igual)
host  touch mod_instance.cpp + build 3 -> 0455a757...                             (igual)
ui    build 1 -> 6c0440b31d0f0b091a7419553c94e891524032f68cb7843944980dacf8d63f4a
ui    build 2 -> 6c0440b31d0f0b091a7419553c94e891524032f68cb7843944980dacf8d63f4a   (igual)
```

Suite e comportamento não mudaram: `--selftest` 83 pass / 0 fail; `--attach --exec` devolve
`place=137629355240872 ws=Workspace players=<n> c3=0.501960813999176` (n é volátil: 16 na primeira
medição, 20 na segunda — jogadores entram e saem, não é defeito).

## Correção nas notas anteriores

`release-notes-v3.2.0.md` fica com o hash `1f3f92fe…` marcado como **artefato não reproduzível**;
o hash canônico do host a partir de agora é o de build `--Brepro`. Tags anteriores não foram movidas.

## Hashes desta release

| arquivo | SHA-256 (build `--Brepro`) |
|---|---|
| `C:\hv\mo-rbx-host.exe` | ~~`0455a757…`~~ **HASH INVALIDO** — binario de build anterior; ver v3.2.2 |
| `C:\hv\mo-rbx-ui.exe` | ~~`6c0440b3…`~~ **HASH INVALIDO** — idem; ver v3.2.2 |
| `C:\hv\mo-client.dll` (payload in-process, inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

## Known issues

1. `game:GetObjects` continua o bloqueio dominante do corpus (5 de 24 scripts) — fronteira in-process.
2. `Rect` inexistente (`lib/windui.lua:38`).
3. `FUNCIONA 0/24` no ledger: os 12 `ran=yes` são scripts curtos de teste, sem UI — falta veredito
   do dono e um script que de fato suba interface.
