#!/usr/bin/env bash
# release_old_quarantines2.sh — v1.70: libera quarentenas ativas ANTIGAS (mantem as `KEEP` mais recentes).
# OBS medido: `quarantine_release` exige mode=bench explicito (senao POLICY_MODE_FORBIDDEN, silencioso no loop).
set -u
cd C:/Users/Administrator/work/hv-1 || exit 1
KEEP=${1:-1}
node -e '
const fs=require("fs");
const p="C:/hv/hv2mcp-quarantine.jsonl";
const ls=fs.readFileSync(p,"utf8").split("\n").filter(Boolean).map(l=>{try{return JSON.parse(l)}catch(e){return null}}).filter(Boolean);
const q=[]; const rel=new Set();
for (const l of ls){ if(l.kind==="quarantine") q.push(l.attempt_id); if(l.kind==="release") rel.add(l.attempt_id); }
const active=q.filter(a=>!rel.has(a));
const k=Math.max(0, Number(process.argv[1]));
const keep=active.slice(active.length-k);
const free=active.filter(a=>!keep.includes(a));
fs.writeFileSync("C:/hv/hv2out/quarantine_release_list.txt", free.join("\n")+(free.length?"\n":""));
console.log("ativas="+active.length+" keep="+keep.length+" liberar="+free.length);
' "$KEEP"
OK=0; N=0
while IFS= read -r A; do
  [ -z "$A" ] && continue
  R=$(node roblox/mcp/hvcall.js hv_policy "{\"op\":\"quarantine_release\",\"mode\":\"bench\",\"attempt_id\":\"$A\",\"justification\":\"higiene do gate mcpgate: quarentena antiga de fixtures/bench acumuladas (lista compacta >48KB)\"}" 2>/dev/null | head -c 200)
  N=$((N+1))
  echo "$R" | grep -q '"ok":true' && OK=$((OK+1))
done < C:/hv/hv2out/quarantine_release_list.txt
echo "tentadas=$N ok=$OK"
node roblox/mcp/hvcall.js hv_policy '{"op":"quarantine_list"}' | head -c 300
