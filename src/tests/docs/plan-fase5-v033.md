# Plano de Implementacao - Fase 5: Coexistencia vgk/SVM (v0.33)

## Objetivo
Destravar o carregamento do Vanguard (vgk.sys) com o HvCore residente. Hoje o init
do vgk falha (SCM erro 647) porque o VMRUN do vgk cai no intercept do HvCore
(InterceptMisc2=VMRUN|VMMCALL) e o slow path responde LAUNCH_FAIL. Sem vgk
carregado, o modulo M nao tem callbacks para neutralizar — e' o bloqueio central
do caminho Vanguard-ativo.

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
