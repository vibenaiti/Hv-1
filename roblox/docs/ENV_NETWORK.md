# ENV_NETWORK.md — o bootstrapper (Fishstrap) falhando por rede, e o que foi feito

Data: 2026-11-18 · Máquina: `windows-felipe` (Ethernet Realtek 2.5GbE, 192.168.1.2)

## 1. O erro exato (log do Fishstrap, 13:09 e 13:20)

```
[Deployment::GetInfo] Failed to contact clientsettingscdn! Falling back to clientsettings...
(0x80004005) System.Net.Http.HttpRequestException: A connection attempt failed because the connected
  party did not properly respond after a period of time ... (clientsettingscdn.roblox.com:443)
  ---> System.Net.Sockets.SocketException (10060): ...
[Bootstrapper::HandleConnectionError] Connectivity check failed
(0x80131509) System.InvalidOperationException: The request message was already sent. Cannot send the
  same request message multiple times.
   at Bloxstrap.RobloxInterfaces.Deployment.GetInfo(...)
```

Duas coisas somadas:

1. **`clientsettingscdn.roblox.com:443` sem resposta** (SocketException 10060 = timeout de connect).
2. **Defeito do próprio Fishstrap**: ao falhar, a checagem de conectividade **reenvia o mesmo
   `HttpRequestMessage`** que já foi enviado; o .NET recusa (`InvalidOperationException`) e o
   bootstrapper aborta com essa exceção em vez do erro real de rede. Ou seja: o sintoma visível
   ("Connectivity check failed… request message was already sent") **esconde** a causa.

## 2. Causa medida (o que NÃO era)

- **Não é falta de internet**: `example.com`, `cloudflare.com`, `microsoft.com` → 3/3 OK.
- **Não é o arquivo hosts** (não havia bloqueio) e **não é DNS quebrado de forma geral**
  (15/15 consultas OK no resolvedor do sistema, 8.8.8.8 e 1.1.1.1).
- **Resposta ERRADA do resolvedor do sistema para hosts específicos**: `clientsettingscdn.roblox.com`
  vinha como `2804:f30:0:10::30` — que é **o próprio endereço do DNS do provedor** — e
  `setup.rbxcdn.com` idem. Via DoH (443, fora do port-53) os registros A corretos aparecem
  (`92.123.8.196/205` para o setup). O .NET conectava no endereço bogus → 10060.
- **Adaptador fantasma**: existe um adaptador `Tailscale` (túnel, 100.73.54.43) anunciando
  `DNS Servers: fec0:0:0:ffff::1%1` — um DNS que **não responde** (o clássico endereço legado
  site-local). Isso provoca stalls intermitentes de ~2 s na resolução (visto em `nslookup`:
  "timeout was 2 seconds" antes de responder), o que derruba clientes HTTP com timeout curto.
- **Perda de TCP/443 nas bordas Roblox, upstream**: medindo IP a IP com `curl --resolve`
  (imune a DNS/hosts), a taxa de sucesso varia de **0/3 a 3/3** entre minutos
  (ex.: `setup.rbxcdn.com 92.123.8.196` = 3/3; `clientsettingscdn 108.138.14.89` = 2/3 numa medição e
  0/3 minutos depois). Não há conserto local para isso.

## 3. O que foi aplicado (tudo reversível)

| # | mudança | onde | reverter |
|---|---|---|---|
| 1 | `tailscale set --accept-dns=false` (tira o DNS morto do caminho; a VPN continua) | estado do Tailscale | `tailscale set --accept-dns=true` |
| 2 | Pins no hosts para os hosts do bootstrap + github | `C:\Windows\System32\drivers\etc\hosts` (bloco `HV-1`) | apagar o bloco ou restaurar `hosts.bak-hv1-*` |
| 3 | `CheckForUpdates: false` (menos chamadas de rede no launch) | `%LOCALAPPDATA%\Fishstrap\Settings.json` | restaurar `Settings.json.bak-hv1` |
| 4 | `roblox/tool/launch_client.sh` — sobe o cliente direto, sem bootstrapper | repo | — |
| 5 | `roblox/tool/fix_bootstrap_network.sh` — reaplica 1+2 medindo os IPs | repo | — |

Pins ativos hoje: `clientsettingscdn=108.138.14.89`, `setup.rbxcdn=92.123.8.205`,
`clientsettings=128.116.86.3`, `github.com=4.228.31.150`, `api.github.com=4.228.31.149`.
**São um retrato do momento**: esses IPs de CDN rotacionam — se voltar a falhar, rode o
`fix_bootstrap_network.sh` (ele mede e regrava).

## 4. Resultado medido

- **Fishstrap voltou a subir o cliente** (execução 13:23): `InitializeConnectivity → Got
  https://setup-ak.rbxcdn.com as the optimal base URL` → `Bootstrapper::Run: Connectivity check
  finished` → `Deployment::GetInfo: deploy info for production` → **cliente rodando (pid 10020)**,
  sem `SocketException`/`InvalidOperationException` no log.
- **Caminho determinístico (sem rede)**: `bash roblox/tool/launch_client.sh` →
  `LAUNCH versao_instalada=version-2c6fd5e09aaf4cfa` + `LAUNCH_OK cliente_rodando=1 (t=2s)`.

## 5. Pontos fracos declarados

1. **A perda de ~1/3 a 100% dos TCP/443 para as bordas Roblox é upstream** (rota/DPI do provedor ou
   do caminho). Nenhum conserto local a elimina; o que dá é reduzir a exposição (pins + menos chamadas)
   e ter o caminho direto.
2. **O bug de reenvio é do Fishstrap** (`GetInfo` reusa o `HttpRequestMessage`). Se o CDN expirar, o
   erro final continuará sendo a `InvalidOperationException` — não é código nosso e não foi corrigido.
3. **Os pins do hosts envelhecem** (IPs de CDN rotacionam). O script mede, mas é um retrato.
4. `1.1.1.1` e `8.8.8.8` em **443** falham 3/3 nesta rede (provável bloqueio a endpoints de DoH);
   por isso a verdade de DNS foi obtida pelo DoH do Cloudflare **via HTTPS** (`cloudflare-dns.com`).

## 6. Retentativa no bootstrapper (medido)

O Fishstrap **não retenta**: uma falha de rede mata a execução. Como cada tentativa tem ~2/3 de chance de
passar (medido por IP com `curl --resolve`), `roblox/tool/start_fishstrap.sh` repete a execução e decide
sucesso/falha pelo estado real:

```
ATTEMPT 1: FALHA (falha_de_rede_no_log, t~18s)
ATTEMPT 2: FALHA (falha_de_rede_no_log, t~18s)
ATTEMPT 3: SUCESSO (cliente_rodando, t~4s)
FISHSTRAP_OK: cliente rodando apos 3 tentativa(s)
```

Re-pin medido hoje: `clientsettingscdn.roblox.com` estava fixado em `108.138.14.89` (**0/3** de connect) e
foi trocado por `23.202.25.127` (**2/3**). `setup.rbxcdn.com` segue `92.123.8.205` (1/3 — nenhum candidato
passou de 1/3 nesta janela).

### Uso (para continuarmos)

```
bash roblox/tool/start_fishstrap.sh "roblox-player:1+launchmode:play"   # sobe o cliente pelo Fishstrap, com retentativa
bash roblox/tool/launch_client.sh                                       # caminho direto, sem rede (2 s medidos)
bash roblox/tool/fix_bootstrap_network.sh                               # remede os IPs e regrave os pins
```

## 7. Reinstalação completa do Fishstrap (feita em 2026-11-18)

**Alvo**: `v3.3.0` (a última release). Estado antes: app **3.2.1** (15.668.291 B); o instalador que existia
em `%USERPROFILE%\Downloads` era **3.1.2** (mais velho que o instalado — não servia).

**O download (a parte difícil)**: `github.com:443` estava em fase ruim (~1/6 a 2/3 de sucesso). O
`roblox/tool/fetch_fishstrap.py` alterna o URL direto do release e o endpoint da API (que redireciona para
`release-assets.githubusercontent.com`, fixado no hosts em 185.199.110/111.133 — medidos alcançáveis).

```
ATTEMPT 1..8: bytes=0 (Connection timed out after ~8 s)
ATTEMPT 9: bytes=15693379   -> FETCH_OK
  sha256=84dade8c05c42f5d7a110f9173f4caf3bb73134fadc4916b20098f99a0955421
  confere_tamanho_da_API=True (API=15693379)     <- tamanho declarado pela API do GitHub confere
```

**A reinstalação** (`roblox/tool/reinstall_fishstrap.sh`, medido):

```
2) backup da config em C:/hv/fishstrap-backup-20261118-105507 (Settings/State/Data/RobloxState + Modifications/CustomThemes)
3) app afastado para ...\Fishstrap.old-20261118-105507 (Versions/ e Downloads/ PRESERVADOS e devolvidos)
4) instalador silencioso (/S) rc=0 -> app instalado: 15693379 bytes
5) config restaurada + CheckForUpdates = False
6) app_bytes=15693379 | versao=3.3.0 | clientes preservados=1 | app antigo em Fishstrap.old-20261118-105507
```

**Verificação de launch (após a reinstalação)**:

```
ATTEMPT 1: SUCESSO (cliente_rodando, t~2s)
FISHSTRAP_OK: cliente rodando apos 1 tentativa(s)
log: erros_de_rede=0 | Got https://setup-ak.rbxcdn.com as the optimal base URL
     Bootstrapper::Run: Connectivity check finished | Deployment::GetInfo: Getting deploy info
```

**Ponto de atenção medido**: o próprio Fishstrap 3.3.0 **limpou** o cliente antigo
(`version-63eb6055af4e4688` sumiu; ficou só o LIVE `version-2c6fd5e09aaf4cfa`) e podou a cache
`Downloads/` de 742 MB para 218 MB. Nada do que usamos foi perdido (o cliente que interessa é o LIVE).

**Reverter**: a pasta antiga está em `%LOCALAPPDATA%\Fishstrap.old-20261118-105507` e a config em
`C:/hv/fishstrap-backup-20261118-105507`.

## 8. Segunda queixa: `clientsettings.roblox.com:443` (o host de FALLBACK) tambem expirando

Erro relatado (mesma cadeia, agora no fallback):

```
System.Net.Http.HttpRequestException: A connection attempt failed because the connected party did not
properly respond after a period of time ... (clientsettings.roblox.com:443)
  ---> System.Net.Sockets.SocketException: ...
```

Medido: **nao e' o host, e' a perda aleatoria de TCP/443**. Rodando 4 tentativas por IP com
`curl --resolve` (imune a DNS/hosts), o MESMO IP muda de taxa entre minutos:

```
clientsettingscdn.roblox.com:  108.138.14.89 -> 3/4 (depois 1/4) | 108.138.14.49 -> 1/4 (depois 2/4)
                               108.138.14.25 -> 0/4 | 23.202.25.127 -> 0/4
clientsettings.roblox.com:     128.116.45.3 (DoH atual) -> 1/4 (depois 2/4) | 128.116.86.3 -> 0/4
setup.rbxcdn.com:              92.123.8.205 -> 1/3 | 92.123.8.196 -> 3/3 (numa janela) / 1/3 (noutra)
```

Correcao aplicada: o bloco do hosts agora tem **varios candidatos por host, do melhor medido para o pior**
(o Windows tenta em ordem, entao mais linhas = mais chance por chamada):

```
108.138.14.89 / 108.138.14.49 / 23.202.25.127   clientsettingscdn.roblox.com
128.116.45.3 / 128.116.86.3                     clientsettings.roblox.com
92.123.8.205 / 92.123.8.196                     setup.rbxcdn.com
```

Veredito com a URL real (4 tentativas, ja' com os pinos novos):
`clientsettingscdn -> 200 200 000 000`, `clientsettings -> 000 000 000 200`, `setup.rbxcdn -> 000 000 000 403`.

E a verificacao de launch (retentativa do `start_fishstrap.sh`):

```
ATTEMPT 1: SUCESSO (cliente_rodando, t~6s)
FISHSTRAP_OK: cliente rodando apos 1 tentativa(s)
log: erros_de_rede=0 | optimal base URL = setup-aws.rbxcdn.com | GetInfo: Getting deploy info
```

**Ponto fraco que fica:** ~50% das chamadas ainda falham por perda upstream; o que impede a UI de travar e'
a retentativa (o Fishstrap nao retenta sozinho) — 3 tentativas cobrem ~87% se cada uma valer 50%, e o
`launch_client.sh` cobre o resto sem rede.

## 9. O teste que o usuario pediu: "90% e' a nossa modificacao" — medido, e o desfecho

### 9.1 O aviso de settings NÃO era parsing: era o arquivo AUSENTE

O aviso "settings couldn't be loaded" veio do meu reinstall interrompido: a pasta do app foi afastada, o
3.3.0 foi instalado e a **restauração da config não chegou a rodar** (o comando foi interrompido). Estado
medido na hora: `%LOCALAPPDATA%\Fishstrap` com `Fishstrap.exe` + `Versions/` + `Logs/` e **`Settings.json`
AUSENTE**. Restaurado do backup `C:/hv/fishstrap-backup-20261118-105507`:

```
Settings.json      1485 B  -> 44 chaves  CheckForUpdates=False   (JSON valido, sem BOM: bytes iniciais 7b 0d 0a)
RobloxState.json   4085 B  -> VersionGuid=version-2c6fd5e09aaf4cfa
Data.json / State.json / Modifications/ / CustomThemes/  -> restaurados
```

Depois disso o proprio app regravou (`[JsonManager<Settings>::Save] Save complete!`) e o arquivo ficou com
1518 B / 45 chaves, sem BOM. **O aviso era arquivo faltando, não JSON inválido.**

### 9.2 A/B da configuração de rede (3 execuções por estado, mesmo alvo, mesma máquina)

```
COM os nossos pins no hosts:
  run 1: base_url_ok=1 getinfo_called=1 getinfo_socket_err=1 cliente=0
  run 2: base_url_ok=1 getinfo_called=1 getinfo_socket_err=0 cliente=1
  run 3: base_url_ok=1 getinfo_called=1 getinfo_socket_err=1 cliente=1      -> 2/3 subiram

SEM as nossas mudancas (hosts original + Tailscale aceitando DNS):
  run 1: base_url_ok=1 getinfo_called=1 getinfo_socket_err=0 cliente=1
  run 2: base_url_ok=1 getinfo_called=1 getinfo_socket_err=0 cliente=1
  run 3: base_url_ok=1 getinfo_called=1 getinfo_socket_err=1 cliente=1      -> 3/3 subiram
```

**Conclusão medida:** com n=3 a diferença (2/3 vs 3/3) está dentro do ruído da perda aleatória de TCP/443
— as nossas mudanças **não eram a causa**, e o estado vanilla mediu igual ou melhor. Por isso o estado
final é **vanilla**: hosts restaurado ao original, `tailscale --accept-dns=true` de volta, `CheckForUpdates`
de volta a `true`.

### 9.3 O que era real, e ficou documentado

Sem os pins, o resolvedor do sistema **não devolve NADA** para `clientsettingscdn.roblox.com` (resposta
vazia; `clientsettings.roblox.com` resolve 128.116.86.3 ✓). Isso custa **um timeout de ~21 s por
lançamento** e explica o `SocketException 10060` do log — mas o fallback (`clientsettings`) resolve e
funciona, então o cliente sobe (3/3 no teste).

### 9.4 Estado final (vanilla) verificado agora

```
hosts: sem pins nossos (só as linhas do Tailscale)      tailscale CorpDNS: true
Fishstrap.exe: sha256 84dade8c… (3.3.0)                 Settings.json: 45 chaves, CheckForUpdates=True, sem BOM
launch: ATTEMPT 1: SUCESSO (cliente_rodando, t~4s)  ->  FISHSTRAP_OK: cliente rodando apos 1 tentativa(s)
```

O que continua sendo "nosso" e **não toca a rede**: `roblox/tool/start_fishstrap.sh` (retenta o bootstrapper,
porque ele não retenta sozinho e o bug do `HttpRequestMessage` reenviado é dele) e
`roblox/tool/launch_client.sh` (sobe o cliente direto, sem rede: medido 2 s).
