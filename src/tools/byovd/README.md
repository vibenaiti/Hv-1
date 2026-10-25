# BYOVD Pipeline — Hv-1 (bancada AMD, Win10 19045, SB ON)

Caminho de carga e primitivas via driver vulnerável assinado.
**Contexto de ambiente (2026-10-23):** Secure Boot ON real (Vanguard exige).
EfiGuard/bootkit morto com SB; PatchGuard VIVO (0x109/0x18 já observado).
Blocklist MS de drivers vulneráveis DESABILITADA nesta bancada (verificado
via `kdu` banner: "MSFT Driver block list is disabled") — victim drivers
assinados carregam livremente. VBS/HVCI off (vsmlaunchtype=Off).

## Componente central

`C:\hvstack_v2\kdu\bin\kdu.exe` (KDU v1.5.0 build local 2026-10-22)
Provider default da bancada: **#30 AMDRyzenMasterDriver**
(`\\.\AMDRyzenMasterDriverV20`, funciona com SB ON — validado 10/23).

## Matriz de primitivas (validadas = marcadas)

| Primitiva | Comando | Estado |
|---|---|---|
| Mapear driver unsigned (DSE bypass) | `kdu -prv 30 -map <sys>` | ✅ validado 10/23 com SB ON |
| Ler memória virtual de processo | `kdu -prv 30 -dmp <pid>` NAO suportado pelo prv30 (sem handle interface) — usar byovd-phys + CR3 walk | ✅ parcial
| Remover PPL de processo | `kdu -prv 30 -ps <pid>` | pendente |
| Lançar processo como PPL-AM / WinTcb | `kdu -prv 30 -pse|-psw <cmd>` | pendente |
| Desligar mitigations de processo | `kdu -prv 30 -pm|-pm1|-pm2 <pid>` | pendente |
| Physmem R/W crua (RMDRV) | `byovd-phys read|dump <pa> <size>` (IOCTL 0x81112F08/0x81112F0C) | ✅ validado 10/23 — cross-check idêntico vs `hvctl proberead` (PA 0x1000) |

## Playbooks

### Carregar HvCore (SB on)
```
pwsh tools/byovd/hv-load.ps1 [-Resident] [-Bitmap 0xffe] [-Wd 600]
```
Faz: kdu map → verifica canal stealth (\\.\NUL) via `hvctl_phaseC status` →
opcionalmente lança resident. Log: C:\hvstack_v2\logs\hv-load-<timestamp>.log

### Carregar HvCore (SB off / emergência)
Boot-start SCM (HvCoreR15) só funciona com EfiGuard ativo (SB off).
Com SB on o serviço fica start=disabled — NÃO reabilitar sem desligar SB.

### Ler memória de processo protegido (playbook 10.2 do dossiê)
```
kdu -prv 30 -dmp <pid>   # dump completo para arquivo
```

### Matar/desprivilegiar processo protegido (playbook 10.1)
```
kdu -prv 30 -ps <pid>    # remove PPL -> taskkill/TerminateProcess normal
```

## Cleanup (artefatos planejados para crash-safe)
- kdu remove o victim driver sozinho após cada comando.
- O driver mapeado (HvCore) é por-boot: reboot limpa.
- Canal stealth: hook em \Driver\Null não desinstala (por design); some no reboot.

## Restrições PG (PatchGuard vivo sob SB-on)
- NÃO registrar notify callbacks (PsSet*NotifyRoutine) de imagem mapeada:
  0x109/0x18 em ~30min (validado 10/23; gate StealthImageNotify=0 default).
- Hook de MajorFunction (\Driver\Null): sobreviveu 3.5h de soak 10/23;
  vigiar 0x109/0x1c. Fallback planejado: canal por shared-memory polling.
- Estruturas que PG vigia (dossiê §7 + capturas): notify callouts SIM;
  driver objects pendente de confirmação.

Victim persistido: `C:\hv\AMDRyzenMasterDriver.sys` (LOLDrivers mirror, sha256 7e81beae78e1..., build 2018, device `\\.\AMDRyzenMasterDriverV13`). Build: `src\tools\byovd\build-byovd.bat`. Load via `byovd-phys load` (SCM demand-start; driver ASSINADO — SB on nao bloqueia, blocklist MS desabilitada).

**Known issue (10/23)**: `kdu -prv 30 -dmp` com HvCore RESIDENT ativo = freeze mudo (sem dump; reboot). Sem resident: limpo. Regra: primitivas de victim driver SEM resident armado; com resident, usar as primitivas do proprio HvCore (proberead/NPT).

## Ferramentas auxiliares
- `objenum.c` — enumera Object Manager (\??, \Device, \Driver) de user-mode p/ achar devices de drivers alvo. Foi assim que achamos `\Device\vgk_PLZNOHACK` (10/24).
