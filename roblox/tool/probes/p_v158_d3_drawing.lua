-- p_v158_d3_drawing.lua — D3 (parcial): o overlay Drawing do PRODUTO + caixa por projecao no cliente REAL.
-- Roda no host anexado ao pid 20060. Mede: FOV (graus), ViewportSize, WorldToViewportPoint de alvo real,
-- caixa por 2 pontos vs formula tan(fov/2), e o round-trip do objeto Drawing (Square).
local out = {}
local function say(s) out[#out + 1] = s end

local cam = workspace.CurrentCamera
say('cam=' .. tostring(cam) .. ' tipo=' .. type(cam))
if type(cam) == 'userdata' then
	local okF, fov = pcall(function() return cam.FieldOfView end)
	local okV, vp = pcall(function() return cam.ViewportSize end)
	say('FieldOfView ok=' .. tostring(okF) .. ' valor=' .. tostring(fov) .. ' | ViewportSize ok=' .. tostring(okV) ..
		' valor=' .. tostring(vp))

	-- alvo real: primeiro Model com HumanoidRootPart no workspace
	local target, tname
	local okW, kids = pcall(function() return workspace:GetChildren() end)
	if okW and type(kids) == 'table' then
		for _, m in ipairs(kids) do
			if m:IsA('Model') then
				local hrp = m:FindFirstChild('HumanoidRootPart')
				if hrp then target, tname = hrp, m.Name break end
			end
		end
	end
	say('alvo=' .. tostring(tname or 'nenhum'))
	if target and type(fov) == 'number' and vp then
		local okP, px, py, pz = pcall(function() local v = cam:WorldToViewportPoint(target.Position) return v.X, v.Y, v.Z end)
		say('W2S ok=' .. tostring(okP) .. ' -> ' .. tostring(px) .. ',' .. tostring(py) .. ' z=' .. tostring(pz))

		local h = 5
		local okT, pTop = pcall(function() return cam:WorldToViewportPoint(target.Position + Vector3.new(0, h/2, 0)) end)
		local okB, pBot = pcall(function() return cam:WorldToViewportPoint(target.Position - Vector3.new(0, h/2, 0)) end)
		if okT and okB then
			local boxProj = math.abs(pBot.Y - pTop.Y)
			local cpos = cam.CFrame.Position
			local dist = (target.Position - cpos).Magnitude
			local boxTan = h / dist * (vp.Y / 2) / math.tan(math.rad(fov / 2))
			say(string.format('box_proj=%.1f box_tan=%.1f razao=%.3f dist=%.1f viewport=%.0fx%.0f fov=%.1f',
				boxProj, boxTan, boxProj / boxTan, dist, vp.X, vp.Y, fov))
			say(string.format('caixa_dentro=(%s,%s)-(%s,%s) viewport=(0,0)-(%d,%d)',
				tostring(math.floor(math.min(pTop.X, pBot.X))), tostring(math.floor(math.min(pTop.Y, pBot.Y))),
				tostring(math.floor(math.max(pTop.X, pBot.X))), tostring(math.floor(math.max(pTop.Y, pBot.Y))),
				math.floor(vp.X), math.floor(vp.Y)))
		end
	end
end

-- round-trip do Drawing (overlay GDI do produto)
say('Drawing=' .. type(Drawing))
if Drawing then
	local ok, sq = pcall(function() return Drawing.new('Square') end)
	say('Drawing.new(Square) ok=' .. tostring(ok) .. ' tipo=' .. type(sq))
	if ok and type(sq) == 'userdata' then
		pcall(function()
			sq.Size = Vector2.new(120, 200)
			sq.Position = Vector2.new(300, 250)
			sq.Color = Color3.fromRGB(0, 200, 255)
			sq.Thickness = 2
			sq.Visible = true
		end)
		local okR, size = pcall(function() return sq.Size end)
		local okP2, pos = pcall(function() return sq.Position end)
		say('size_roundtrip=' .. tostring(okR) .. ' pos_roundtrip=' .. tostring(okP2) ..
			' size=' .. tostring(size) .. ' pos=' .. tostring(pos))
	end
end
say('hv1.pid=' .. tostring(hv1.pid) .. ' target_pid=' .. tostring(hv1.target_pid))
print(table.concat(out, '\n'))