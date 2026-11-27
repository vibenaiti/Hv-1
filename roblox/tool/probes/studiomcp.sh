#!/usr/bin/env bash
# studiomcp.sh <tool> '<args-json>' [wait_s]
# Chama o MCP embutido do Studio (StudioMCP.exe, stdio JSON-RPC, newline-delimited).
# Ordem importa: initialize + notifications/initialized, espera o bind (~5 s), depois tools/call.
set -u
TOOL=${1:?tool}
ARGS=${2:-{}}
WAIT=${3:-30}
EXE="/c/Program Files/Roblox/Versions/version-8d7a1009c17e4ff8/StudioMCP.exe"
cd "$(dirname "$EXE")" || exit 2
{
  printf '%s\n' '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"hermes","version":"1.0"}}}'
  sleep 5
  printf '%s\n' '{"jsonrpc":"2.0","method":"notifications/initialized"}'
  printf '%s\n' "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"$TOOL\",\"arguments\":$ARGS}}"
  sleep "$WAIT"
} | ./StudioMCP.exe 2>/dev/null | grep -F '"id":2' | head -3