# HV-2 v3.2.2 — hashes reais: o build passa a emitir o próprio SHA-256

Data: 2026-11-14 · máquina `SecHex-T0LZZT1` · repo `vibenaiti/Hv-1`

## O que estava errado (medido)

A verificação da v3.2.1 reprovou uma checagem real: o hash do host nas notas **não**
correspondia ao binário. Causa raiz encontrada — e não é o `/Brepro`:

```
cmd.exe /c "roblox/build/build-host.bat"      -> 'roblox' is not recognized as an internal or external command
cmd.exe /c "C:/Users/.../roblox/build/…bat"   -> BUILD-OK, exit 0
```

`cmd.exe` não resolve caminho relativo com barra normal vindo do bash: **a build não rodava**,
o `link` não era executado e o arquivo em disco continuava o antigo. Como eu media o SHA-256 com um
comando separado, registrei o hash de um binário que a "última build" nem tinha produzido.

Prova de que agora roda de verdade (caminho absoluto, mtime muda em cada build e o resultado é
estável):

```
build 1 -> f4c5ef069b628f38f0a252b022b60038df7af08ef80522afab3062651d2298c8   mtime 1794710750
build 2 -> f4c5ef069b628f38f0a252b022b60038df7af08ef80522afab3062651d2298c8   mtime 1794710754
(touch em mod_instance.cpp + build 3 -> mesmo hash)
```

## O que mudou

1. `build-host.bat` e `build-ui.bat` agora **imprimem o SHA-256 do binário que acabaram de gerar**
   (`Get-FileHash`), logo após `BUILD-OK`. A nota de release passa a citar o hash que a própria
   build emitiu — nunca um medido depois, por outro comando.
2. Correção das notas anteriores: `release-notes-v3.2.0.md` e `release-notes-v3.2.1.md` ficam com os
   hashes do host/ui marcados como **inválidos (binário de build anterior)**, com o motivo.
   As tags `v3.2.0` e `v3.2.1` **não** foram movidas.

## Hashes desta release (emitidos pelas próprias builds)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `f4c5ef069b628f38f0a252b022b60038df7af08ef80522afab3062651d2298c8` |
| `C:\hv\mo-rbx-ui.exe` | `4dd5b549ff8fa7457f718698f60a0e1f79d1fd571cdf9ae2b1ddfb301ee25c26` |
| `C:\hv\mo-client.dll` (payload in-process, inalterado nesta linha) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Conferido por medição independente (`sha256sum`) depois da build: os dois valores batem.

## Regressão medida com os binários desta release

```
selftest                      83 pass / 0 fail        (exit 0)
--attach --run 2.lua          canal=UM pid=13664      (exit 0)
--attach --run 2.lua --hv     exit 1, nomeia os DOIS canais (UM="nao tentado", HV="… err=1")
--attach --exec (game/ws)     place=137629355240872  ws=Workspace  wsClass=Workspace
Color3.fromRGB(255,128,0).G   0.501960813999176
painel mo-rbx-ui.exe          sobe e vive 6.2 s (pid 6440) antes de ser encerrado
```

## Known issues

1. `game:GetObjects` continua o bloqueio dominante do corpus (5 de 24) — fronteira in-process.
2. `Rect` inexistente (`lib/windui.lua:38`).
3. `FUNCIONA 0/24` no ledger de veredito: os 12 `ran=yes` são scripts curtos de teste, sem UI.
4. **Regra nova:** nenhuma release cita hash sem esteira que prove o binário — usar o hash que a
   build imprime, e invocar o `.bat` sempre por caminho absoluto.
