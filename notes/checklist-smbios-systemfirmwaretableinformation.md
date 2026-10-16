# Checklist — SMBIOS NtQuerySystemInformation(76) / SystemFirmwareTableInformation

## Objetivo
Fazer `NtQuerySystemInformation(SystemFirmwareTableInformation)` e `GetSystemFirmwareTable('RSMB')` retornarem a tabela SMBIOS emulada (mesmo valor que o path NPT shadow / data-object), eliminando o FAIL do `identitytest`.

## Estado inicial pós-v0.21
- `identitytest` reporta:
  - `SMBIOS status=EMULATED ... PASS` (path do driver HvCore via IOCTL)
  - `SMBIOS SystemFirmwareTableInformation status=NATIVE ... FAIL`
- `smbios edge` PASS em `NtQuerySystemInformation(76) zero-buffer`.
- `stress smbios` PASS.
- HvCore log `hvsmbios.log` mostra provider hook instalado, mas `calls=0` no `hvctl status`.

## Hipóteses testadas e resultados
1. **Provider handler hook na lista:** descartada. A lista `ExpFirmwareTableProviderListHead` foi mapeada corretamente; o handler RSMB é `nt!WmipRawSMBiosTableHandler`. O hook nunca é chamado (`calls=0`) — kernel CFG (`guard_dispatch_icall`) bloqueia a troca do ponteiro de função.
2. **Redirecionar `nt!WmipSMBiosTablePhysicalAddress` para página física alocada:** descartada. Mesmo com a variável apontando para nossa página spoof, `GetSystemFirmwareTable` continuou lendo a página original `PA=0x79862000` (provado escrevendo "ABCDEFGH" na original e observando a mudança no resultado).
3. **Patch in-place do conteúdo da página física original:** **funcionou**. Mapear `PA=0x79862000`, salvar os bytes originais, copiar a shadow table e restaurar no remove faz `NtQuerySystemInformation(76)` e `GetSystemFirmwareTable('RSMB')` retornarem a tabela emulada.

## Implementação v0.22
- `SmbiosPatchPhysicalTable`: localiza `nt!WmipGetSMBiosTableData` e as variáveis `WmipSMBiosTablePhysicalAddress`/`WmipSMBiosTableLength`, mapeia o endereço físico original com `MmMapIoSpaceEx(..., MmNonCachedUnordered)`, salva bytes originais e copia a shadow table.
- `SmbiosRestorePhysicalTable`: copia os bytes originais de volta e desmapeia.
- Logging de hashes FNV-1a (original/shadow/after) para diagnóstico.

## Passos
- [x] Mapear estrutura real do provider entry no ntoskrnl da build 19041
- [x] Confirmar que provider hook é bloqueado por CFG (calls=0)
- [x] Testar redirecionamento de `WmipSMBiosTablePhysicalAddress` e descartar
- [x] Implementar patch in-place da página física original
- [x] Build + deploy HvCore_v2
- [x] Validar `identitytest` PASS em `SystemFirmwareTableInformation` (tabela nativa restaurada)
- [x] `stress smbios` PASS
- [x] `smbios edge` PASS
- [ ] R1 bisect suite PASS (em andamento)
- [x] `disk-spoof status` OK / internet estável
- [ ] Commit + release v0.22

## Critério de aceitação
- `identitytest` PASS em todos os itens SMBIOS quando executado a partir de estado nativo.
- Zero BSOD / minidump novo.
- Nenhuma regressão em MAC spoof, DiskSpoof, estabilidade.

## Notas / lições
- O `identitytest` consecutivo sem restaurar o estado nativo falha por design: o segundo profile usa o hash spoofed como "nativo", e a shadow table HIC não muda. Isso é esperado; o driver não restaura automaticamente ao final do teste. Para re-executar, pare e reinicie o serviço `HvCore_v2` (o unload chama `HicSmbiosGlobalCleanup` → `SmbiosRestorePhysicalTable`).
- Durante a investigação a página física `0x79862000` foi acidentalmente corrompida com "ABCDEFGH" via debugger (`!eb`). Foi necessário restaurar os 2714 bytes originais a partir do dump `native7986.txt` para recuperar um baseline nativo confiável. **Nunca escrever diretamente na página SMBIOS física com debugger em produção.**
- `MmMapIoSpaceEx` com cache type `MmNonCached` falha para a região da firmware table; `MmNonCachedUnordered` (4) e tamanho alinhado a página são necessários.
