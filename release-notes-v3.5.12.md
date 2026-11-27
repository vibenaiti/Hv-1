# HV-2 v3.5.12 — correcao de JSON no `--inject-flash` (achada pela verificacao ad-hoc)

Data: 2026-11-15 · cliente `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1` · **sem mudanca de
compilacao dos tres binarios publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. Defeito

`hv_b1 --inject-flash` emitia `"eax_value": null_0` quando o resultado **nao chegava** (caminho
`have==0`, cenario C). `null_0` nao e' JSON: qualquer parser morre em `Expecting ',' delimiter`.
O defeito so' aparecia no caminho de falha — as execucoes de controle anteriores sempre tinham
`eax` (cenario A) e por isso nunca o tocaram. Corrigido para `null` literal:

```c
if (have) fprintf(jf, "  \"eax_value\": %llu,\n", eax_v);
else      fprintf(jf, "  \"eax_value\": null,\n");
```

## 2. Como foi pego (verificacao ad-hoc, 21 checagens)

Script fora do repo (`%TEMP%\hermes-verify-p12b-flash-v2.sh`), nao e' a suite: build dos dois
artefatos, `py_compile` das 3 sondas, `bash -n` do runner, controle positivo (alvo de controle +
`--inject-flash`), controle negativo (`--state` errado -> cenario B), caminho `have==0` forcado
(`--luau-load-rva 0x0` derruba o alvo de controle) e `--poll-fast` sem secao.

```
RESULTADO AD-HOC: 21 PASS / 0 FAIL   (SCRIPT_EXIT=0)
```

Dois defeitos de harness tambem apareceram e foram corrigidos no script: (a) dois `flashvictim.exe`
vivos escrevendo no MESMO arquivo de log faziam o RVA sair vazio -> `load_rva=0` -> chamada no
header do PE; (b) leitura do JSON antes do processo sair. **Nao eram defeitos de produto**, mas o
primeiro mascarava o segundo.

## 3. Estado

`verify-all` continua 18 PASS / 0 FAIL / 0 SKIP; o instrumento flash segue sem veredito de
`luau_load` (premissa de RVA refutada em `docs/P1.2b-FLASH-2026-11-15.md` §5).