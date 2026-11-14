-- t_A_supported.lua : so' capacidades que o HV-2 tem de verdade (bit, task, string, table)
local acc = 0
local t = {}
for i = 1, 200 do
    t[#t + 1] = bit.band(i * 7, 0xFF) + (bit.bxor(i, 3) % 16)
end
for _, v in ipairs(t) do acc = acc + v end
task.spawn(function() end)
print("[t_A] acc=" .. tostring(acc) .. " n=" .. tostring(#t))
