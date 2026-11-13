# Compilador acoplado — darklua 0.19.0

O produto tem dois caminhos de compilação, e nenhum deles é caseiro:

1. **Execução**: texto Luau → `Luau::compile` (VM release/745, mesma do client 0.745.x)
   → `luau_load`. É o compilador oficial da linguagem, sem transpilação.
2. **Transformação**: `rbxcc.exe` → `darklua.exe` (Rust, `seaofvoices/darklua` v0.19.0,
   binário oficial `darklua-windows-x86_64.zip`).

## Para que serve cada modo

| Modo | Comando | Saída | Verificação feita |
|---|---|---|---|
| `downlevel` | `rbxcc downlevel in.luau out.lua` | Luau → Lua 5.1/5.4 | `mo-rbx-host.exe --check out.lua` = `SYNTAX-OK` (453 B de saída para o caso de teste) |
| `bundle` | `rbxcc bundle main.luau out.lua` | `require("./x")` inline num arquivo | executado no host: imprime `mul=42` (410 B) |
| `minify` | `rbxcc minify in out` | só minificação | usado por demanda |

## Regras pinadas (`luau2lua.json5`)

`remove_types`, `remove_attribute`, `make_assignment_local`, `remove_continue`,
`remove_compound_assignment`, `remove_interpolated_string`, `remove_if_expression`,
`remove_floor_division`, `convert_luau_number`, `remove_debug_profiling`,
`convert_local_function_to_assign`, `remove_nil_declaration`.

Caso exercitado (`tests` de bancada): `--!strict`, `+=`, `//`, `string interp`,
`continue`, `if-expr`, `0b1010` → saída sem resíduo (`grep` por `+=|-=|//|\`|continue` = 0
linhas) e `0b1010` virou `0xa`, `7 // 2` virou `math.floor(7 / 2)`.

Schema validado contra o binário: campos desconhecidos são erro duro
(`ERROR > invalid configuration file ... unknown field`). Duas correções foram feitas
por medição, não por suposição: `output.format` não existe no darklua 0.19 e
`bundle.requires` é `bundle.require_mode`.

## Integração no produto

- `rbxcc.exe` procura o darklua nesta ordem: `RBXCC_DARKLUA` → ao lado do exe →
  `C:\hv\darklua\darklua.exe`. Sem binário: `rc=3` com mensagem, nunca execução silenciosa.
- A UI chama `bundle` **só** quando o script contém `require("./` ou `require("../`
  (`maybe_bundle` em `src/mo-rbx-ui.cpp`); o resto executa direto, sem subprocesso.
  Falha do bundle é logada e o script original roda (comportamento declarado).
- `downlevel` existe para runtimes Lua 5.1/5.4 externos; a VM do produto é Luau.

## Limites

- darklua não é embutido: 2,9 MB de binário Rust não entram no `.exe` sem vendorizar.
- `bundle` não faz resolução de `require` por instância (`game:GetService`), só caminho.
- `downlevel` não emula a API Roblox: só remove sintaxe. Bibliotecas (`Vector3`, `task`,
  `Drawing`) continuam sendo responsabilidade do runtime de destino.