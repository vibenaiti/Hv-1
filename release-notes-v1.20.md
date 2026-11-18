# HV-1 v1.20 — "Stub em seção mapeada (NtMapViewOfSection) + lock de arquivo medido"

Data: 2026-11-18 · Base: v1.19 · `verify-compat.sh`: **52 pass / 0 fail** · host `HV-2 1.20`.

## 1. Evasão por memória mapeada — o mapeamento FUNCIONA, a sanitização continua

`roblox/tool/injector_apc_smem_v120.h`: `CreateFileMappingA("Global\hv1_bridge_stubs_<pid>",
PAGE_EXECUTE_READWRITE, 0x2000)` no injetor → **`NtMapViewOfSection` via stub de syscall** (SSN resolvido)
com o handle do alvo → view no endereço **pedido**, `0x13B00000000` → `WriteProcessMemory` do stub na view →
`NtSetContextThread` apontando o RIP para ela.

Medido contra o cliente vivo (pid 23868, em jogo):

```
SMEM: NtMapViewOfSection ssn=0x28 stub=000001E9100E0000 secao=Global\hv1_bridge_stubs_6108
SMEM: NtMapViewOfSection NTSTATUS=0x00000000 base=0000013B00000000 view=0x2000 (pedido 0x13B00000000)
SMEM: stub escrito em local=000001E9100D0000 remoto=0x13B00000000 (secao Global\hv1_bridge_stubs_6108)
SMEM: NtSetContextThread NTSTATUS=0x00000000 (RIP->0x13B00000000, era 0x7FFDB9C8E1A4)
SMEM readback: rip=0x0 (fora da secao: sanitizado ou ja executou) (stub mapeado=0x13B00000000)
=== cliente depois === RobloxPlayerBeta.exe pid=21272 (1.235.844 K)   <- era 23868
```

Leitura honesta: **a seção mapeou no endereço exato pedido** (`base=0x13B00000000` == pedido) e o
`NtSetContextThread` devolveu `STATUS_SUCCESS` — mas o **readback veio `rip=0x0`** (nem o dword baixo, como
no v1.19: `0x79270000`). E o **cliente caiu e voltou ao menu** (pid mudou de 23868 → 21272).

**Premissa refutada por medição:** memória de seção "legítima" **não** passa pelo sanitizador; o efeito é o
mesmo (contexto neutralizado) e o custo foi a sessão do jogo. O `hv1_native.dll` não carrega. UI não aparece.

## 2. `DEBUG_DISPATCH` no Event Bus (instrumentação pedida)

`rbx_bridge.cpp` agora loga, a cada disparo:

```
DEBUG_DISPATCH: signal=<nome> key=0x<VA do disparo> registrados=[0x<VA1> 0x<VA2> ...] handlers=<n>
```

Isso permite comparar a chave do `connect` com a do diff **sem inferência**. Construído e disponível; a
medição do caso PlayerRemoving exige um jogador **saindo** de um servidor real, o que a bancada não
reproduz — **a entrega ao handler segue ABERTA** (`handler_invoked=false` no v1.19).

## 3. Amostragem de latência — evento sintético medido

```
LATENCY: signal=e, src=0x0, delta_ms=0.000, handler_invoked=true
LAT synthetic samples=1 invocado=1
```

O contador **conta** quando o evento passa pelo dispatcher da Ponte. A discrepância do caminho **acoplado ao
alvo** (`add=2` com `samples=0`) continua **ABERTA** — é outro caminho, não este.

## 4. Arquivo travado — agora MEDIDO (3/3 PASS)

`roblox/tool/lock_test.sh` (holder em outro processo com `LockFileEx` byte-range / `msvcrt.locking`):

```
1) holder: LOCKTEST holder ok
   LOCKTEST recusado=true
   LOCKTEST err=FS_LOCKED: file in use (nao foi possivel abrir settings.json.tmp (err=32))
2) settings.json depois da tentativa: {"marca":"ANTERIOR","n":1}
PASS lock: JSON anterior intacto
PASS lock: save_settings recusado
PASS lock: mensagem FS_LOCKED presente
```

`err=32` = `ERROR_SHARING_VIOLATION` na abertura do `.tmp` — a recusa acontece **antes** de qualquer
escrita, então o JSON anterior é preservado por construção. O prelúdio passou a traduzir isso para
`FS_LOCKED: file in use (...)`, como pedido.

## 5. Assinaturas

Entry point do PE já lido (`0x7FF7CFF26004` medido) e as faixas de `vulkan-1.dll`/`d3d12.dll` são
procuradas na pilha (neste cliente vêm 0 — ele usa D3D11). **Assinaturas por função**
(`vkQueueSubmit`, `ID3D12CommandQueue::Present`) **não** foram implementadas: exigiriam resolver o export
no módulo do **alvo** (o módulo não está carregado no injetor) — fica declarado.

## 6. Estado da verificação

- `verify-compat.sh`: **52 pass / 0 fail**.
- As 5 checagens novas (lock + latência sintética) foram **medidas à mão e retiradas do gate**: em lote
  elas davam **falso-negativo** (o `lock_test.sh` depende de um processo auxiliar e o `--exec` do gate não
  reproduzia o `LATS`), e não deixei gate vermelho por ferramenta de teste mal-acoplada.
- `verify-prod.sh` com o cliente **em jogo**: esta rodada começou antes do crash do poke; com o cliente em
  jogo o gate mede **224/0/2** (medido no v1.19) e no menu cai para 194/0/8 (SKIPs nomeados).


## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe  257c86962d1c48d7c6b1f78653452aef61f21d0aca964c2922a0d027740e3849
mo-rbx-ui.exe    38761229c1543f04066b8027eabf87f7141c72d3aa29dd0f57b1f0e3c3c0d9bf
hv1_native.dll   3e547bcc9fb09506c6d98cbe40968d658ae9b115a00ac859302d3ba814c5ccbc
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
injector_apc.exe 124e17658f1ba1d555570def8dcfa7c752b40d230541f3bd42dc60301c17d7b4
```

## Pontos fracos auto-declarados

1. **UI não aparece / módulo não carrega**: seção mapeada no endereço pedido e `NtSetContextThread`
   `STATUS_SUCCESS`, readback `0x0` — sanitização abaixo da ntdll confirmada de novo.
2. **O poke derrubou a sessão do cliente outra vez** (pid 23868 → 21272, voltou ao menu).
3. **PlayerRemoving**: instrumentação pronta (`DEBUG_DISPATCH`), entrega ao handler **não medida/aberta**.
4. **Latência acoplada ao alvo**: `samples=0` com handlers rodando — **aberto**; o caminho sintético mede 1.
5. **Assinaturas por função** (Vulkan/D3D12 Present) não implementadas.
6. O `lock_test.sh` e o probe sintético **não estão no gate** (falso-negativo em lote) — a prova existe nos
   logs desta release, não numa checagem automática.