# HV-2 v3.5.18 — raiz do `hmodule=0x0`: 577 (ERROR_INVALID_IMAGE_HASH) + CRT 0xC000071C

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. O número que faltava

`hv_dr` passou a chamar `GetLastError()` **dentro do alvo**, logo após o `LoadLibraryA` do detour:

```
MEASURE detour: hmodule=0x0 getlasterror=577
```

**577 = ERROR_INVALID_IMAGE_HASH.** Não é caminho relativo, não é ACL, não é IL: o mesmo
`C:/hv/dr_i2.dll` carrega no alvo de controle.

## 2. Não é política do SO

```
GetProcessMitigationPolicy(BinarySignature) flags=0x0
(StoreSignedOnly=0 MicrosoftSignedOnly=0 MitigationOptIn=0 AuditOnly=0)
```

A política de assinatura do Windows está desligada e o load ainda falha com 577 → a recusa é do hook
de loader da proteção do cliente.

## 3. Fallback da diretiva: CreateRemoteThread(LoadLibraryW)

```
MEASURE crt: create_err=0 exit=0xC000071C modulo_no_alvo=nao
```

Thread criada, morre em `0xC000071C` antes de carregar imagem (mesmo código medido no B1).

## 4. JSON do caminho de falha (campos pedidos)

`C:\hv\dr_result.json`:

```json
{"pid":24592,"veh_installed":false,"stage":0,"hmodule":0,"error_code":577,
 "crt_hmodule":0,"crt_exit":3221227292,"crt_thread_err":0,
 "dr_armed":[],"hits":0,"captured_state":0,"alive":true}
```

O JSON agora é emitido **também** quando a injeção falha (antes só existia no caminho de sucesso), e
traz `hmodule`, `error_code`, `crt_*`, `dr_armed`, `hits`, `captured_state`.

## 5. O que continua valendo e o que muda

- VEH + DR continuam **provados** no controle: `rcx=0xA1A1A1A1`, `r8=0xC3C3`, `r9=0xD4D4`, buffer
  `5A*16` em `rdx`, hit em 0 ms, 4/4 desarmados, alvo vivo.
- No cliente, **nenhuma imagem entra** (577 / 0xC000071C). O VEH tem de ser **código dinâmico** na
  página própria (o mesmo mecanismo do detour de 311 B já provado), com
  `RtlAddVectoredExceptionHandler` chamado de dentro do detour.
- Round-robin automático segue não implementado (arma até 4 alvos; o one-shot libera o DR).
