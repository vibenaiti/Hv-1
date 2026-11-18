#!/usr/bin/env bash
# fix_bootstrap_network.sh — v1.19: conserta o caminho de rede do bootstrapper (Fishstrap/Bloxstrap).
#
# MEDIDO nesta maquina, antes do conserto:
#   * resolvedor do sistema devolvendo 2804:f30:0:10::30 (o proprio endereco do DNS do ISP) para
#     clientsettingscdn.roblox.com -> o .NET tentava conectar nisso e morria com SocketException 10060;
#   * adaptador fantasma "Tailscale" anunciando DNS fec0:0:0:ffff::1%1 (nao responde) -> resolucao
#     intermitente com stalls de ~2 s;
#   * ~1/3 dos TCP/443 para as bordas Roblox falham mesmo no IP certo (upstream);
#   * Fishstrap, ao falhar, tenta reenviar o MESMO HttpRequestMessage -> InvalidOperationException
#     ("The request message was already sent") e o cliente nunca sobe.
#
# O que este script faz:
#   1. desliga o DNS do Tailscale (mantem a VPN)                                       [reversivel]
#   2. para cada host do bootstrap: colhe candidatos (resolvedor do sistema + DoH) e MEDE 3x cada
#      com curl --resolve (imune a DNS/hosts); grava no hosts o candidato com melhor taxa      [reversivel]
#   3. confere o resultado com ping (que USA o hosts) e imprime o veredito
#
# Uso: bash roblox/tool/fix_bootstrap_network.sh [--dry-run]
set -u
DRY=0
[ "${1:-}" = "--dry-run" ] && DRY=1
HOSTS=/c/Windows/System32/drivers/etc/hosts
MARK_BEGIN="# --- HV-1 fix_bootstrap_network"
MARK_END="# --- fim HV-1 fix_bootstrap_network"

say() { echo "$@"; }

# ---- 1) Tailscale: tira o DNS dele do caminho ----
TS="/c/Program Files/Tailscale/tailscale.exe"
if [ -x "$TS" ]; then
  say "== 1) Tailscale =="
  say "   $(MSYS2_ARG_CONV_EXCL='*' "$TS" status 2>&1 | head -1)"
  if [ "$DRY" = "0" ]; then
    MSYS2_ARG_CONV_EXCL='*' "$TS" set --accept-dns=false >/dev/null 2>&1 \
      && say "   accept-dns=false aplicado (a VPN segue funcionando; reverter: tailscale set --accept-dns=true)" \
      || say "   FALHOU ao aplicar accept-dns=false"
  else
    say "   (dry-run) aplicaria: tailscale set --accept-dns=false"
  fi
fi

# ---- 2) hosts: candidatos medidos ----
probe() {   # probe <host> <ip> -> taxa de sucesso em 3 tentativas
  local h="$1" ip="$2" ok=0 i c
  for i in 1 2 3; do
    c=$(MSYS2_ARG_CONV_EXCL='*' curl.exe -sS -m 8 --connect-timeout 6 --resolve "$h:443:$ip" \
        -o NUL -w "%{http_code}" "https://$h/version" 2>/dev/null)
    [ "${c:-0}" = "200" ] || [ "${c:-0}" = "301" ] || [ "${c:-0}" = "302" ] && ok=$((ok+1))
  done
  echo "$ok"
}
doh_ips() {  # A records via DoH (443), contornando o resolvedor do sistema
  MSYS2_ARG_CONV_EXCL='*' curl.exe -sS -m 20 -H "accept: application/dns-json" \
    "https://cloudflare-dns.com/dns-query?name=$1&type=A" 2>/dev/null \
    | tr ',' '\n' | grep -oE '"data":"[0-9.]+"' | cut -d'"' -f4 | head -3
}
sys_ip() {   # resposta do resolvedor do sistema (usando ping, que respeita o hosts)
  MSYS2_ARG_CONV_EXCL='*' ping.exe -n 1 -w 2000 "$1" 2>/dev/null | head -2 \
    | grep -oE "\[?[0-9]{1,3}(\.[0-9]{1,3}){3}\]?" | head -1 | tr -d '[]'
}

say ""
say "== 2) medindo candidatos por host (3 tentativas cada, via IP direto) =="
declare -A BEST
for h in clientsettingscdn.roblox.com setup.rbxcdn.com clientsettings.roblox.com; do
  best_ip=""; best_ok=-1
  cands="$(doh_ips $h) $(sys_ip $h)"
  for ip in $cands; do
    case "$ip" in *[!0-9.]*|"") continue;; esac
    ok=$(probe "$h" "$ip")
    say "   $h  $ip -> $ok/3"
    if [ "$ok" -gt "$best_ok" ]; then best_ok=$ok; best_ip=$ip; fi
  done
  if [ -n "$best_ip" ] && [ "$best_ok" -gt 0 ]; then BEST[$h]="$best_ip"; fi
  say "   => escolhido: $h -> ${best_ip:-nenhum} ($best_ok/3)"
done

# ---- 3) grava o bloco no hosts (idempotente) ----
say ""
say "== 3) hosts =="
if [ "$DRY" = "0" ]; then
  if grep -q "$MARK_BEGIN" "$HOSTS"; then
    cp "$HOSTS" "$HOSTS.bak-hv1-$(date +%Y%m%d%H%M%S)"
    "/c/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe" - "$HOSTS" <<'PY'
import sys, re
p = sys.argv[1]
d = open(p, 'r', encoding='utf-8', errors='replace', newline='').read()
d = re.sub(r'# --- HV-1 fix_bootstrap_network.*?# --- fim HV-1 fix_bootstrap_network[^\n]*\r?\n', '', d, flags=re.S)
open(p, 'w', encoding='utf-8', errors='replace', newline='').write(d)
PY
    say "   bloco anterior removido (backup feito)"
  else
    cp "$HOSTS" "$HOSTS.bak-hv1-$(date +%Y%m%d%H%M%S)"
  fi
  {
    echo "$MARK_BEGIN (2026-11-18) ---"
    echo "# IPs medidos nesta maquina com curl --resolve (3 tentativas). Reverter: apagar este bloco"
    echo "# ou restaurar o hosts.bak-hv1-*."
    for h in "${!BEST[@]}"; do echo -e "${BEST[$h]}\t$h"; done
    echo "$MARK_END ---"
  } >> "$HOSTS"
  say "   pins gravados: $(for h in "${!BEST[@]}"; do echo -n "$h=${BEST[$h]} "; done)"
else
  say "   (dry-run) gravaria: $(for h in "${!BEST[@]}"; do echo -n "$h=${BEST[$h]} "; done)"
fi

# ---- 4) veredito ----
say ""
say "== 4) veredito (ping usa o hosts) =="
for h in clientsettingscdn.roblox.com setup.rbxcdn.com clientsettings.roblox.com; do
  ip=$(sys_ip "$h")
  rc=000
  [ -n "$ip" ] && rc=$(MSYS2_ARG_CONV_EXCL='*' curl.exe -sS -m 10 --connect-timeout 8 -o NUL -w "%{http_code}" "https://$h/version" 2>/dev/null)
  say "   $h -> $ip  http=${rc:-000}"
done
say "   (a taxa de falha de ~1/3 no TCP/443 para as bordas Roblox e' upstream: nao ha' conserto local)"
say "   (o bug de reenvio do HttpRequestMessage e' do proprio Fishstrap e continua se o CDN expirar)"
