# HV-2 v3.5.2 — findstate elege a VM pelas globais do engine

Escopo: `roblox/tool/probes/findstate.py` e `verify_vm.py` passam a eleger a `lua_State` pelas
globais do engine (`game`, `workspace`, `Instance`, `task`), em vez de so' pelo `threadCount`.
Sem mudanca de compilacao: nenhum `.c/.cpp/.h` tocado, binarios identicos aos da v3.5.1
(`mo-rbx-host.exe 8877ea20…`, `mo-rbx-ui.exe f2d36fa4…`, `mo-client.dll a46c86d1…`, hashes
completos em `release-notes-v3.5.1.md`). Tag: `v3.5.2`.