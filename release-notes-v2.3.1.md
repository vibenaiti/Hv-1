# v2.3.1 — correções achadas auditando um script real (Storage Hunters / RayVoid)

Release de correção. A auditoria de um script externo de 1,18 MB derrubou **três defeitos
reais** do loader — dois deles impediam qualquer script grande ou que chame `getgenv()` de
funcionar. O roteiro completo está em `roblox/docs/AUDIT-storage-hunters.md`.

## Defeitos corrigidos (medidos)

1. **`game:HttpGet` truncava em 512 KiB.** Buffer fixo `char body[524288]` no painel; o
   script auditado tem **1.184.665 bytes** → chegava cortado e não compilava
   (`[mcp] payload nao compilou`). Agora é buffer dinâmico de **8 MiB**, devolve o tamanho
   real e um **2º retorno booleano `truncated`** (e loga se truncar).
2. **`getgenv` era tabela, não função.** `executor_api` sobrescrevia o `getgenv` do `mod_env`
   com a própria tabela global, e `getgenv()` estourava *"attempt to call a table value"* —
   quebrava a `compat.lua` (rc=2 na linha 13) e todo script que chama `getgenv()`.
   Agora `getgenv`/`getrenv` são **função** (UNC/Wave): `getgenv()` devolve `_G` e
   `getgenv().x` continua funcionando.
3. **`getfenv(f)` ignorava o argumento** e sempre devolvia `_G`; **`setfenv` não existia**.
   Implementados de verdade (`lua_getfenv`/`lua_setfenv`). `debug.getinfo` ganhou alias para
   `debug.info` (Luau só tem o segundo, payload ofuscado pede o primeiro).
4. **Instrumentação de auditoria**: `HV2_TRACE_INST=1` faz a metatable de Instance registrar
   qualquer método/propriedade ausente que for chamado — desligado por padrão.

## Resultado no script auditado

| Etapa | Antes | Depois |
|---|---|---|
| download | 524288 bytes (truncado) | **1184665 bytes** (íntegro) |
| compilação | falhava | **compila** |
| execução | nunca chegava a rodar | imprime `[SH] Storage Hunter build: dev` e então falha |
| `compat.lua` | rc=2 (linha 13) | **rc=0** |
| `getgenv()` | erro | função, OK |

A falha restante é **interna ao VM Lua-em-Lua do payload** (todas as molduras do traceback em
`loadstring:10`), e foi descartada por medição a hipótese de global ausente, `rawget`,
método de instância ausente, erro de compilação do chunk interno, `debug.getinfo` e
`getfenv`/`setfenv`. Próximo passo documentado: decodificar o blob para nomear a dependência.

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx-ui.exe | 1476096 | `039025BC50A6D679D70968706D5B3D5EEB2DA5187E7D6663DA3DD095A3910E94` |
| mo-rbx-host.exe | 1415168 | `26DA5D51E40948FD617A38655DA9C5B6B9C5F6571F47840336FF41FFA4B106FA` |
| mo-rbx.exe | 232448 | `5ADFE192284368630E3D2A47A260F3351B2ABA36B02F799D5DFF1E6CAEB0BCEA` |
| hv2ctl.exe | 790016 | `C62D7C637E80B3C5289857A5963DFFBC1FC98797342A6B9FAB8BEA15025E41D5` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

Selftest: **64 pass / 0 fail em 4010 ms**; manifesto 18 módulos / 111 funções.

## Known issues

- O script auditado ainda não roda: falha dentro do VM do payload. Não há implementação
  honesta para hooks/remotes sem injeção; a classificação final exige decodificar o blob.
- `FETCH` do painel (WinINet) não segue redirect; `hv_library fetch` (MCP) segue até 3.
- `scripts`/bytecode segue `partial`; autoload repete a cada execução; cron de testes pendente.
- Absent por desenho: hookfunction, newcclosure, getrawmetatable, hookmetamethod,
  getconnections, firesignal, decompile, WebSocket, Instance.new.

## Diretriz registrada no vault

O MCP é tratado como produto em evolução permanente: **todo uso deve deixar o MCP melhor**
(nova ferramenta, campo ou correção), com objetivo de dar ao agente **controle total do
executor e do jogo-alvo**, acima do controle que o usuário tem pela UI. Nota no vault:
`Hv-2-MCP-Diretriz.md`.