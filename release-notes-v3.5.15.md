# HV-2 v3.5.15 — hv_snoop: JSON válido + `--abs` (correções achadas na verificação ad-hoc)

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. JSON inválido no `hv_snoop`

O tool escrevia `"shm_name": "Global\hv1_snoop"` com barra invertida crua. Qualquer consumidor morria
em `Invalid \escape`. Corrigido com `json_esc` (mesma rotina do `hv_b1`). Pego pela verificação
ad-hoc, não por revisão de código.

## 2. `--abs`: sítio como VA absoluto

`--sites` só aceitava RVA do módulo do alvo. Com `--abs` o valor é usado como VA — necessário para
espionar export de DLL de sistema (o rebase é feito pelo módulo do alvo, não pelo da DLL).

Medido nesta rodada (cliente pid 22100, 3 s cada):

```
user32!PeekMessageW  VA 0x7FFDB81BA150  hits = 7.936 / 11.324 / 8.092   alvo vivo, unhook 1/1
kernel32!GetTickCount64 VA 0x7FFDB8C86070  → vprotect err=87 (página não protegivível)
```

Nota de repetibilidade: a mesma invocação deu `hits=0` em duas janelas e ~8-11 mil em três — o cliente
tem períodos em que não bombeia mensagem. A verificação passou a repetir até 3x antes de concluir.

## 3. Verificação ad-hoc desta rodada

16 PASS / 0 FAIL (exit 0): build dos 3 artefatos, `py_compile`, `callee_abi` com hexdump (+ fallback
`0x266A470` quando a página do loader está guardada), self-test quente com unhook, bloqueio 5/5 nos
alvos do cliente (87 + prólogo guardado), `SetThreadContext` 6/6.
