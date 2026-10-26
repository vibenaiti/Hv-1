# Release Notes — v0.50 (2026-10-26)

## Módulo O — read hardening e scan fail-closed

- Todos os requests MO passam a iniciar por `MO_REQUEST_MAGIC`; o gate existe no hook de `\Device\Null` e nos 8 handlers, cobrindo também o caminho SCM.
- IOCTL MO malformado, com magic incorreto ou input menor que 4 bytes é repassado ao dispatch original do Null sem alterar o buffer.
- `MmCopyVirtualMemory` foi removido dos caminhos do módulo O. Attach/PEB e read/write/scan usam CR3-walk + cópia física; falha de tradução não possui fallback por VA.
- `MoHandleCheatScan` copia o pattern para buffer kernel antes de zerar a response METHOD_BUFFERED. Isso corrige o alias que transformava o pattern em zeros e retornava matches inválidos. Validações de tamanho e limites do loop foram endurecidas.

## Evidência

- Build WDK 10.0.28000 sem erros; `HvCore_v2.sys` 249344 bytes, SHA-256 `5b89a4e62bab361fa0783995ad790bdd1ac301235ac1fcea26198b296fc97f11`.
- Ping válido antes/depois dos testes negativos: `flags=2147483648`.
- Bad magic e short buffer: `ERROR_INVALID_FUNCTION`, output intacto, `NEGATIVE-PASS`.
- Notepad: attach retornou CR3/PEB/base/size; leitura da base retornou `4D 5A`; scan de 4 páginas retornou exatamente `base+0`, confirmado por nova leitura.

## Pendências

- Fase B (A6/A7) não executada: depende do fix de sessão 1 do plano 002 e janela do tester.
- Não houve soak em boot limpo. O re-map no mesmo boot deixa duas imagens com watchdogs competindo pelo hook; não repetir double-map. Próxima validação de estabilidade deve ocorrer após boot natural.
- WIP findpos/radar @file e as ferramentas de input não fazem parte desta release.
