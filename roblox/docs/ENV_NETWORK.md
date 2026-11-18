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
