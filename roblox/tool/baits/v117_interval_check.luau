-- v117_interval_check.luau — v1.17: intervalo configuravel do Event Bus + deduplicacao.
local antes = hv1.signal.stats().interval_ms
local antigo = hv1.signal.set_interval(8)
local depois = hv1.signal.stats().interval_ms
print(string.format("V117INT default=%d antigo=%d novo=%d", antes, antigo, depois))
local volta = hv1.signal.set_interval(0)          -- 0 volta ao padrao 16
print(string.format("V117INT reset_antigo=%d reset_novo=%d", volta, hv1.signal.stats().interval_ms))
local n = hv1.signal.connect("TesteSinal", 0x1234, function() end)
print("V117INT connect=" .. tostring(n ~= nil) .. " dedup_skipped=" .. tostring(hv1.signal.stats().dedup_skipped))
