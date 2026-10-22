# Plano de Implementacao - Fase 4: Modulo M com Resolucao Dinamica de Offsets (v0.32)

## Objetivo
Re-habilitar o modulo M (M+O Vanguard) no Win10 19045 eliminando os offsets hardcoded
que causaram o BSOD 0x139 em v0.31 (RVAs 0xCEC360+ validos p/ 19041 mas fora do
ntoskrnl de 10.8MB do 19045). Resolver em runtime os enderecos de
PspLoadImageNotifyRoutine / PspCreateThreadNotifyRoutine / PspCreateProcessNotifyRoutine
via disassembly dos setters exportados, com bounds check e validacao de sanidade,
e re-ativar MO_VANGUARD_ENABLE no build.

## Escopo v0.32 (focado, sem creep)
1. **Resolucao dinamica de offsets**
   - `PspLoadImageNotifyRoutine`: localizar via disasm de `PsSetLoadImageNotifyRoutine` (exportada) - procurar LEA RIP-relative para o array de 64 EX_FAST_REF.
   - `PspCreateThreadNotifyRoutine`: idem via `PsSetCreateThreadNotifyRoutine`.
   - `PspCreateProcessNotifyRoutine`: idem via `PsSetCreateProcessNotifyRoutine` (ou variante Ex).
   - Sem PDB, sem download de simbolos: pattern scan + decodificacao minima de instrucoes (MOV/LEA RIP-rel).
2. **Bounds check obrigatorio**
   - Todo endereco resolvido DEVE estar dentro de [ntosBase, ntosBase+ntosSize) (via SystemModuleInformation) antes de qualquer leitura; qualquer falha = fail-closed (modulo inerte, STATUS_NOT_SUPPORTED), nunca escreve.
3. **Validacao de sanidade das entradas**
   - Entradas do array sao EX_FAST_REF (low bits = refcount); decodificar e exigir que o bloco apontado caia em modulo kernel valido; count maximo 64/8/8.
4. **Modo dry-run padrao**
   - `MoKillerDisableCallbacks` ganha modo query-only (resolve + loga enderecos e contagens, sem escrever). Neutralizacao real so com flag de armamento explicita no request IOCTL.
5. **OBJECT_TYPE.CallbackList**
   - Manter offset 0xC8, mas validar ObjectType (PsProcessType/PsThreadType exportados) e cada LIST_ENTRY com MmIsAddressValid antes de caminhar; limite de iteracoes (anti-loop).
6. **Re-enable do build**
   - Recolocar `/DMO_VANGUARD_ENABLE=1` + objetos M+O no build-phaseC-spoof.bat apos testes dry-run PASS.
7. **Testes**
   - Kernel test `t_callback_offsets.c`: valida resolucao vs valores conhecidos do 19045 (obtidos via KD/dump).
   - Dry-run no boot real: log dos 3 arrays + contagens de callbacks vgk.
   - Neutralizacao com Vanguard ativo sob bootkit EfiGuard (caminho v0.30).

## Checklist
- [x] 1. Pesquisa LUNE: tecnicas verificadas de resolucao dinamica + PatchGuard watch-set por build (gap byovd-master).
- [x] 2. Implementar resolucao dinamica (v0.32c: stub-follow de `call rel32` do export + primeiro LEA RIP-rel cuja target cai na .data do ntos + scoring EX_FAST_REF 64 slots). Ground truth via disasm do ntoskrnl 10.0.19041.7181: 0xCEC360/0xCEC560/0xCEC760.
- [x] 3. Bounds check contra ntoskrnl + fail-closed.
- [x] 4. Validacao EX_FAST_REF + limites de array + distincao dos 3 arrays.
- [x] 5. Modo dry-run default + flag ARM (0x8) + alvo explicito (0x10, validado contra modulo carregado) p/ teste sem Vanguard.
- [x] 6. Build OK + dry-run no 19045: arrays resolvidos corretos (img=0xCEC360 thr=0xCEC560 prc=0xCEC760, score 64/64, log mo-auto-neutralize.log).
- [x] 7. Re-enable MO_VANGUARD_ENABLE + build OK (HvCore_v2.sys 232960 B).
- [x] 8. Validacao ARM sem Vanguard: driver dummy t_dummy_persist.sys registra PsSetLoadImageNotifyRoutine real; dry-run explicito detected=1; ARM removeu o slot; callback silenciado (fired 344->344); pos-ARM detected=0; unload limpo sem BSOD. OB callbacks: unlink (RemoveEntryList) substituido por Enabled=0 (+0x14) — LUNE/EDRBlind: unlink corrompe quando o kernel libera a entry; este e' o suspeito real do 0x139 da v0.31 (os RVAs hardcoded estavam corretos para o 19045, verificado por disasm).
- [ ] 9. Commit, tag v0.32, push, release com binarios.

## Correcao de atribuicao (0x139 da v0.31)
- A narrativa "offsets errados para 19045" estava ERRADA: os RVAs 0xCEC360/560/760 estao corretos no ntoskrnl 10.0.19041.7181 (disasm + resolucao dinamica em sistema vivo concordam). O 0x139 (P1=4) veio provavelmente do unlink RemoveEntryList na CallbackList do OBJECT_TYPE (corrompe lista quando o kernel libera entries) — mitigado com Enabled=0. Licoes: (a) atribuir causa so com evidencia; (b) nunca unlinkar OB callback entries.

## Bloqueios descobertos (vao p/ Fase 5)
- **vgk falha init com erro 647** (StartService FAILED 647): o VMRUN do Vanguard bate no nosso intercept (InterceptMisc2=VMRUN|VMMCALL) e o slow path responde LAUNCH_FAIL -> init do vgk falha -> driver descarrega. Sem vgk carregado, nao ha callbacks para neutralizar. Fase 5: coexistencia SVM (nested SVM para o guest do vgk, ou emulacao minima do init).
- **Auto-neutralize timing**: PsSetLoadImageNotifyRoutine dispara no MAPPING do vgk.sys, ANTES do DriverEntry registrar callbacks -> no notify, detected=0 sempre. Para neutralizacao real no boot: acao retardada (work item/timer apos o DriverEntry do vgk) — depende da Fase 5 (vgk precisa conseguir carregar primeiro).
- vgk boot path: servico vgk SYSTEM_START falha (exit 31/647) enquanto o HvCore segura SVM.

## Riscos e mitigacoes
- **PatchGuard vigia os arrays**: se watch-set confirmado (LUNE), mitigar com janela curta de modificacao ou NPT shadow da pagina do array (hypervisor proprio - leitura PG ve original, leitura do SO ve modificado). Decisao apos evidencia.
- **Assinatura nao casa em build futura**: fail-closed torna erro inerte (sem escrita).
- **vgk re-registra callbacks**: fora de escopo nesta fase; registrar como backlog.
- **Detectacao do bootkit/EfiGuard por AC**: etapa separada (Fase 5), nao misturar.

## Notas
- Nao usar offsets hardcoded por build como fallback: ausencia de match = inerte.
- Manter caminho bootkit v0.30/v0.31 como base de teste.
- Toda alteracao commitada deve manter build OK e estado funcional.
- Evidencia da pesquisa LUNE alimenta `references/evidence-gaps.md` do byovd-master (gap: PatchGuard watch-set por build).
