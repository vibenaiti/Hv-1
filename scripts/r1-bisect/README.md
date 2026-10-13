# R1 multi-CPU freeze bisect

Script reprodutível para exercitar o hypervisor com 1/2/3/5 CPUs residentes e capturar taxa de vmexits e NPF (Nested Page Faults) imediatamente antes de um eventual freeze ou watchdog eject.

## Uso

```powershell
.\r1-bisect.ps1 -Bitmap 0x2  -ResideSeconds 120   # 1 CPU
.\r1-bisect.ps1 -Bitmap 0x6  -ResideSeconds 120   # 2 CPUs
.\r1-bisect.ps1 -Bitmap 0xE  -ResideSeconds 120   # 3 CPUs
.\r1-bisect.ps1 -Bitmap 0x3E -ResideSeconds 120 -Churn  # 5 CPUs + churn
```

Parâmetros:
- `-Bitmap` — máscara de CPUs a submeter ao launch residente.
- `-ResideSeconds` — tempo a manter o hypervisor residente.
- `-WdSeconds` — watchdog; padrão = `ResideSeconds + 30`.
- `-PollerCadenceMs` — cadência do poller (padrão 200ms).
- `-StallThresholdSeconds` — considera freeze se `VmExitCount` não mudar por esse tempo.
- `-Churn` — dispara processos leves para perturbar o scheduler e acelerar reprodução.
- `-NoMark` — pula `config_rule_test.exe mark/native` se o binário não estiver disponível.

## Saídas

- `r1-bisect-<bitmap>.log` — log principal do teste.
- `r1-bisect-<bitmap>-poller.log` — série temporal de vmexit/s e NPF/s.
- Código de saída: `0` sem freeze, `1` com freeze/stall/watchdog eject.

## Invariantes

- O processo do poller é confinado à CPU 0 nativa (`ProcessorAffinity = 1`) para nunca competir com as CPUs residentes.
- O script faz `phasef teardown` e `sc stop HvCore_v2` no final, mesmo em caso de erro.
- Se o serviço parar antes do fim, o script classifica como freeze e preserva o log do poller.
