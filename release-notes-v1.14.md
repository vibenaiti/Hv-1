# HV-1 v1.14 — "UI Idempotente + Lifecycle" (dedupe por lua_State e reap de órfãos)

Data: 2026-11-18
Base: v1.13 (Execução Mínima). Gate novo `verify-dedupe.sh` **17 pass / 0 fail / 0 skip** (sem build) e o
canônico `bash scripts/run_tests.sh --no-build` fecha **636 pass / 0 fail / 6 skip** nas 15 suítes.

## 1. Idempotência de UI (a queixa do DUP)

**Assinatura**: `(dono, ClassName, Name)` — e o **dono é o `lua_State`** que criou (decisão do pedido:
Script A e Script B, mesmo no mesmo processo, têm "seus" MyHUD). O `g_slot[]` ganhou `owner` (hash do
`lua_State*`), `is_ui` e `script_owned`.

**Onde dispara** (e por que não em todo `Instance.new`):

| gatilho | regra | efeito |
|---|---|---|
| `Instance.new(classe, pai)` de classe de UI | procura irmão vivo com `(dono, classe, nome)` e **pai** | devolve o slot existente (não aloca) — `UI_DEDUP ... idempotente` |
| `sg.Name = "X"` num slot de UI | procura irmão vivo com `(dono, classe, nome)` | **merge**: o proxy passa a apontar para o slot antigo e este é liberado |
| `sg.Parent = pg` num slot de UI | irmão vivo **com pai** | mesmo merge |
| `Instance.new("ScreenGui")` **sem pai**, em laço | não deduplica | 100 criações → 100 slots (medido) |

O último item é obrigatório por medição: a suíte do v1.10 exercita exatamente 100 ScreenGuis sem pai
para provar o cache/reconciler. Deduplicar ali colapsaria o cenário.

**Medido (Ace `test_wave_ui_dedupe.luau`, 14 pass / 0 fail, rodando por `hv1.run`):**

```
DEDUP PASS a.criado (MyHUD (ScreenGui, 0x7FF794AB7DD0, heap=host))
[log] UI_DEDUP: merged class=ScreenGui name=MyHUD -> 0x7FF794AB7DD0 (proxy re-apontado, sem objeto novo)
DEDUP PASS b.idempotente_mesmo_slot (0x…7DD0 vs 0x…7DD0)        <- tostring IDÊNTICO (passo c)
DEDUP PASS d.destroy_ok                                        <- passo d
DEDUP PASS f.va_valida (140701327916496)                        <- passo e/f: slot válido
DEDUP PASS g.exatamente_1_muhud (count=1)
DEDUP DONE pass=14 fail=0
```

**Por lua_State (medido no gate):** o host cria MyHUD e um *wave* (estado próprio) cria MyHUD →
`host=MyHUD (0x…7DD0)` e `wave=MyHUD (0x…8020)`, dois slots distintos ✓.

## 2. Lifecycle (objetos órfãos)

- **Finalizador**: cada proxy já era alocado com `lua_newuserdatadtor` (v1.10). Agora o dtor, além de
  decrementar os proxies, marca `orphan=1` quando o slot é `script_owned` e ficou **sem alça Lua**.
  É C-safe: não chama nada de Lua, só mexe em estado C++ (o `lua_State` pode estar sendo fechado).
- **Reap**: `hv1.bridge.reconcile()` ganhou um 4º passo que **libera** os slots órfãos de script
  (o "Destroy()" do lado do hospedeiro: o objeto sai da hierarquia porque o slot deixa de existir) e
  suja o cache do pai. Medido:

```
[log] SLOT_REAPED: class=ScreenGui name=OrphanProbe remote_ref=0x7FF794AB8270 (orfao, sem alca Lua)
[log] CACHE_RECONCILED: removed=0, active=2, leak=0 (… proxies=4, reaped=1)
DEDUP H reap=1 leak=0 slots_used=2 (antes=2) reaped_total=1
```

**Limite declarado:** um slot **espelhado no cliente** (`live=1`) não pode ser destruído sem execução
de código dentro do RobloxPlayerBeta (bloqueio de `docs/NATIVE.md` §5). O reap o libera e o log diz
explicitamente `[espelho no cliente: Destroy real exige injecao]` — não finge um `Destroy` que não houve.

## 3. `rebind()` (respawn) — preserva e adota

O `rebind()` continua limpando o cache de serviços e o alvo do lock, mas agora **preserva os slots de
UI** e re-aponta o `parent_ref` deles para o `PlayerGui` corrente; slots que nasceram no heap do host são
**adotados** quando o `PlayerGui` aparece:

```
[log] BRIDGE_REBIND: service_cache=1 limpo, lock_target=0x0 liberado, ui_slots_preservados=2 adotados=0 (playergui=0x0)
DEDUP I slots_ui_preservados=2 adotados=0
```

(`adotados=0` porque a bancada não tem `PlayerGui`; a ramo de adoção é o mesmo caminho que roda quando
há — o gate assere a preservação, que é o que dá para medir sem cliente.)

## 4. Impacto no `getgenv`

A idempotência é **por `lua_State`**, então `getgenv()` (global do processo) continua compartilhado, mas
isso **não** faz dois scripts compartilharem o HUD: cada `hv1.run` no mesmo estado compartilha (é o
mesmo dono — comportamento pedido para "rodar o script duas vezes"), e estados diferentes (host × wave)
não. Medido nos dois eixos (ace §4 e gate §4).

## 5. Onde isso é provado

```
bash roblox/tool/verify-dedupe.sh         -> 17 pass / 0 fail / 0 skip
roblox/tool/baits/test_wave_ui_dedupe.luau -> 14 pass / 0 fail (por hv1.run)
bash scripts/run_tests.sh --no-build      -> 636 pass / 0 fail / 6 skip (15 suítes)
```

## Hashes desta release (build reproduzível, /Brepro)

```
mo-rbx-host.exe  a2adf9087e089575ea9af52cb48600b3e960762edec8301a6530fd20beeb3442
mo-rbx-ui.exe    eb82be8aed7073f536708bedb0946cd0ee848d5e332b93ca6bdaaefe073c353c
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
hv1_native.dll   9b4117afe3b2c7713b5a651d663aa1d9049d453f8301913d22ff741065f513be
```

## Pontos fracos auto-declarados

1. **A dedupe é do hv-1, não do engine**: no cliente real dois `Instance.new("ScreenGui")` continuariam
   sendo dois objetos — o que existe aqui é a assinatura do lado da Ponte.
2. **Merge silencioso por `Name`**: escrever `sg.Name = "MyHUD"` num slot cuja assinatura já existe
   re-aponta o proxy. Quem quiser dois HUDs com o mesmo nome precisa dar nomes distintos (é o preço da
   idempotência pedida).
3. **`Destroy()` no cliente não acontece** (espelho) — o reap só libera o slot do host e registra o fato.
4. **Sem persistência entre processos**: as assinaturas vivem no processo; reiniciar o host zera.
5. **`owner` é hash do ponteiro do `lua_State`** (24 bits): colisão teórica entre estados diferentes com
   o mesmo hash é possível, ainda que improvável na bancada. Não há tabela de donos viva para validar.
6. **O reap depende do coletor**: um slot só fica órfão quando o GC do estado coleta o userdata; sem
   `gc_collect` (ou pressão de memória) ele pode ficar vivo até o processo morrer (medido: o ace chama
   `gc_collect()` para tornar o caminho determinístico).
