# Plano de Implementacao - Fase 5: Stealth de Boot / Coexistencia vgk (v0.33)

## Objetivo
Destravar o carregamento do Vanguard (vgk.sys) com o HvCore residente.

## ATRIBUICAO DO 647 — REFEITA POR EVIDENCIA (2026-10-20)
A hipotese inicial ("VMRUN do vgk cai no nosso intercept -> LAUNCH_FAIL") estava
ERRADA. Discriminacao por eliminacao na bancada:
1. NESTED_PROBE (sonda: shadow VM_CR/VM_HSAVE_PA + dump VMCB12 no VMRUN +
   intercepts VMLOAD/VMSAVE/STGI/CLGI/SKINIT + log CPUID SVM) capturou ZERO
   eventos SVM do vgk em 9 tentativas de start -> o vgk falha ANTES de tocar SVM.
2. Com HvCoreR15 totalmente DESCARREGADO (driver fora, sem hypervisor residente)
   mas bootkit ativo: vgk continua falhando 647.
3. Com rollback completo do bootkit (EfiGuard fora do boot, Windows stock): vgk
   carrega e fica RUNNING (exit 0), testsigning No.
CONCLUSAO: o bloqueio e' a DETECCAO DO BOOTKIT EfiGuard pelo vgk (integridade de
kernel/ci.dll, DSE-off, PG state ou rastros UEFI). vgk falha tao cedo que nem
abre seu proprio log (ultimo vgk_*.log de 10/18). Nested SVM (problema #2) so
importa DEPOIS de resolver a deteccao de boot (problema #1) — reordenado abaixo.
Os logs do vgk sao cifrados (binario protegido) — sem leitura direta da razao.

## ATUALIZACAO 2026-10-20 (tarde) — MARCO: NEUTRALIZACAO REAL DO VGK
- Apos o boot stock (sem bootkit), o vgk carregou — e no boot SEGUINTE, JA COM
  BOOTKIT+HvCore reinstalados, o vgk carregou NORMALMENTE (RUNNING, exit 0).
  Hipotese forte: o estado persistente do Vanguard estava danificado (falhas em
  cadeia desde 10/18) e o boot stock o reparou; a atribuicao "deteccao de
  bootkit" ficou NAO CONFIRMADA (a questao pode retornar — pesquisa LUNE
  bootkit-detection segue util).
- Com vgk RUNNING e HvCore residente:
  - Dry-run do modulo M contra vgk REAL: detected=6 (4 notify + 2 OB callbacks).
  - ARM (mo_cli neutralize 0 0xB): 4/4 notify callbacks REMOVIDOS (dry-run
    pos-ARM: notify detected=0); 2/2 OB callbacks desabilitados via Enabled=0
    (count segue 2 por design — Pre/Post permanecem visiveis).
  - Sistema ESTAVEL pos-ARM; vgk segue RUNNING (inerte); zero BSOD/0x109.
- Sonda NESTED_PROBE: zero eventos SVM do vgk em toda a sessao — o vgk NAO
  tentou VMRUN nenhuma vez. Indica que, com SVM ocupado pelo HvCore, o vgk
  carrega em modo degradado (sem virtualizar) em vez de falhar — derruba a
  narrativa "vgk exige SVM funcional" (a falha 647 tinha outra causa, hoje
  atribuida a estado danificado/auto-reparo).
- Pendencias p/ Fase 6: durabilidade do carregamento do vgk nos proximos boots;
  armar auto-neutralize no boot (com acao retardada — notify dispara antes do
  DriverEntry do vgk); confirmar modo do hypervisor do vgk (sonda em janela
  longa / em jogo); re-teste de PatchGuard em janela longa pos-ARM.

## Escopo v0.33 (reordenado por evidencia)
1. Pesquisa LUNE: vetores publicos de deteccao de bootkit/DSE-off por AC
   (integridade ci.dll/g_CiOptions, hash de .text vs disco, PatchGuard state,
   EfiGuardDxe em memoria, rastros EFI runtime, BCD) + a tecnica "DSE re-enable
   apos early-load" (carregar unsigned cedo, restaurar CI antes do AC iniciar) +
   hardening publico de EfiGuard contra deteccao.
2. Implementar stealth de boot conforme evidencia (candidato principal:
   restaurar estado CI/PG a partir do HvCore DriverEntry — BOOT_START roda
   ANTES do vgk SYSTEM_START — para que o vgk veja um kernel coerente).
3. Re-testar: vgk carrega COM bootkit+HvCore (comparavel ao teste stock).
4. (Problema #2, se a evidencia mostrar) SVM init do vgk vs nossos intercepts —
   usar a sonda NESTED_PROBE (ja buildada e validada: captura VMCB12, shadow
   VM_CR/HSAVE) para mapear o fluxo; nested-lite VMCB02 conforme LUNE.
5. Commit, tag v0.33, release.

## Riscos
- Restaurar CI/PG de forma incorreta = PatchGuard 0x109; fail-closed e validacao
  byte-a-byte antes de reverter.
- vgk pode checar vetores adicionais (processo de restauracao visivel) — medir
  por incrementos: um vetor por release de teste.

## Notas
- Nao reabrir: atribuicao 0x139 (unlink OB, v0.32) e 647 (bootkit, acima).
- Manter dry-run como default do modulo M; ARM so com flag explicita.
- NESTED_PROBE permanece no build (/DNESTED_PROBE_ENABLE=1) para o problema #2.

## Contexto verificado (v0.32)
- vgk exige SVM disponivel E funcional: esconder SVM via CPUID quebra o init
  (erro 647, plano fase3); expor SVM mas falhar o VMRUN tambem (erro 647, v0.32).
- Auto-neutralize no boot dispara no mapping do vgk (antes do DriverEntry
  registrar callbacks) -> acao retardada sera necessaria quando o vgk carregar.
- HvCore residente estavel com bootkit EfiGuard; modulo M validado (v0.32).

## Opcoes tecnicas (decisao apos pesquisa LUNE)
1. **Nested SVM "lite"**: emular o suficiente para o init do vgk — VMRUN aceita,
   VMCB do vgk shadowed, exits do guest-do-vgk sintetizados (L2 -> L0 -> L1).
   Complexidade alta; paridade com casos publicos (hv providers aninhados).
2. **SVM pass-through cirurgico**: identificar exatamente o que o init do vgk
   testa (VMRUN smoke test? leitura de VM_CR? MSR SVM?) e emular apenas esse
   caminho minimo, devolvendo sucesso sem virtualizar de fato.
3. **Bloqueio seletivo do vgk-hypervisor**: deixar o vgk carregar mas impedir seu
   VMRUN de forma que ele continue funcionalmente inerte sem falhar o init
   (ex.: injetar #UD apenas apos o ponto de checagem de init — fragil, requer
   conhecimento do fluxo do vgk).

## Escopo v0.33 (inicial)
1. Pesquisa LUNE: tecnicas publicas de coexistencia de hypervisores AMD SVM
   (nested virtualization minima, casos vgk/AC, requisitos exatos do init).
2. Instrumentacao de observacao: logar (via ring/KdPrint) TODOS os exits de
   instrucoes SVM do vgk durante seu init (VMRUN/VMLOAD/VMSAVE/STGI/CLGI/SKINIT +
   MSRs VM_CR/HSAVE_PA), para mapear o fluxo exato que falha — evidencia antes
   de implementar. (Requer intercepts adicionais temporarios.)
3. Decidir opcao (1/2/3) com a evidencia; implementar o minimo para o vgk
   completar o DriverEntry e permanecer carregado.
4. Re-testar: vgk carrega, HvCore estavel, modulo M dry-run detecta callbacks
   do vgk (>0), auto-neutralize com acao retardada (work item) valida ARM em
   ambiente controlado.
5. Commit, tag v0.33, release.

## Riscos
- Nested SVM mal implementado = instabilidade/BSOD do host; escopo "lite" e
  gate fail-closed obrigatorios.
- vgk pode checar timing/comportamento do VMRUN (deteccao) — observar na
  instrumentacao antes de emular.
- PatchGuard/HVCI: fora de escopo ate evidencia.

## Notas
- Nao reabrir a atribuicao do 0x139 (resolvida em v0.32: unlink OB, nao offsets).
- Manter dry-run como default do modulo M; ARM so com flag explicita.
