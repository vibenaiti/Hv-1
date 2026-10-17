# Checklist — TSC spoofing hardening

## Objetivo
Endurecer o TSC spoofing para: (a) nunca fazer o TSC guest regredir (monotonicidade), (b) preservar a taxa de passagem do tempo real mesmo com offset, (c) evitar ajustes de relógio do Windows para trás quando spoof estiver ativo, (d) corrigir bugs observados no `msrtsctest`.

## Estado inicial pós-v0.22
- `msrtsctest 64` FAIL: `VMCB TSC offset requested=250000 programmed=0`.
- Causa identificada: `HvAllocVcpu` no caminho de reuse zera `rp->DynamicTscOffset` e não relê a política global `g_MsrTscPolicies`.
- `HvHalReadTscOffset` faz wrap se offset negativo for maior que host TSC.
- `SvmHandleMsrShadow` recalcula offset em write de `IA32_TSC`, mas não impede que o novo guest TSC seja menor que o anterior.

## Implementação v0.23
1. **Reuse path relê política TSC** — em `lifecycle_phaseC.c`, quando `g_Hv.Vcpus[cpu]` já existe, reler a política global `g_MsrTscPolicies` e atualizar `rp->DynamicTscOffset` / `rp->MsrTscGeneration`.
2. **Monotonicidade do guest TSC** — em `SvmHandleMsrShadow`, writes de `IA32_TSC` são clampados a `max(value, p->LastGuestTsc)`, impedindo regressão do relógio guest.
3. **Preservação da taxa** — offset é constante; `guestTsc = hostTsc + offset`; a taxa de passagem é idêntica à do host. Documentado em `HvHalReadTscOffset`.
4. **Limites de offset** — `HvPhaseDSetTscOffsetLocked` clampa offset para `[-2^47, +2^47]` (~140 anos de TSC a 3.9 GHz), evitando underflow/overflow.
5. **Time sync / relógio do Windows** — comando `hvctl_phaseC.exe tsc-spoof apply <offset>` desabilita `w32time`; `tsc-spoof disable` restaura offset 0 e reabilita `w32time`.
6. **`msrtsctest` PASS** — teste original deve passar.
7. **Testes de regressão** — `identitytest`, `stress smbios`, `smbios edge`, R1 suite PASS.

## Passos
- [x] Mapear código atual (HAL, lifecycle, SVM MSR handler, hvctl teste)
- [x] Identificar causa do FAIL do `msrtsctest`
- [x] Corrigir reuse path para reler policy TSC
- [x] Proteger write de `IA32_TSC` contra regressão
- [x] Adicionar limites de offset em `HvPhaseDSetTscOffsetLocked`
- [x] Implementar controle de time-sync no user-mode (`tsc-spoof`)
- [x] Build + sign + deploy
- [x] `msrtsctest` PASS
- [x] `identitytest` + stress + edge PASS
- [x] R1 suite PASS (0x2/0x6/0xE/0x3E, reside=300s, churn)
- [ ] Commit + release v0.23

## Critério de aceitação
- `msrtsctest` PASS com offset programado corretamente.
- TSC guest nunca regredir durante teste de monotonicidade.
- Sem BSOD / instabilidade / queda de internet.
- Nenhuma regressão nos testes existentes.

## Notas / lições
- O reuse path de vCPU é crítico: qualquer estado global que muda entre launches deve ser relido, não zerado.
- TSC negativo grande pode causar wrap no valor de 64 bits; clampar limites evita underflow.
- Windows time sync (`w32time`) pode puxar o relógio para trás quando vê TSC discontínuo; desabilitar enquanto spoof ativo via user-mode é suficiente para a maioria dos cenários.
