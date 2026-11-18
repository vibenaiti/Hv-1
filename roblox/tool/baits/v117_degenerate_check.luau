-- v117_degenerate_check.luau — v1.17: lookAt no caso degenerado (visao paralela ao up).
-- Pedido: CFrame.lookAt(0,0,0 -> 0,1,0) deve ter LookVector (0,1,0) e UpVector != nil.
local g = CFrame.lookAt(Vector3.new(0, 0, 0), Vector3.new(0, 1, 0))
local lv, uv, rv = g.LookVector, g.UpVector, g.RightVector
local dot_lu = lv.X * uv.X + lv.Y * uv.Y + lv.Z * uv.Z
local dot_lr = lv.X * rv.X + lv.Y * rv.Y + lv.Z * rv.Z
local dot_ur = uv.X * rv.X + uv.Y * rv.Y + uv.Z * rv.Z
print(string.format("V117DEG look=(%.0f,%.0f,%.0f) up=(%.0f,%.0f,%.0f) right=(%.0f,%.0f,%.0f)",
      lv.X, lv.Y, lv.Z, uv.X, uv.Y, uv.Z, rv.X, rv.Y, rv.Z))
print(string.format("V117DEG up_nil=%s ortogonal=%s unitarios=%s",
      tostring(uv == nil),
      tostring(math.abs(dot_lu) < 1e-6 and math.abs(dot_lr) < 1e-6 and math.abs(dot_ur) < 1e-6),
      tostring(math.abs(lv.Magnitude - 1) < 1e-6 and math.abs(uv.Magnitude - 1) < 1e-6 and math.abs(rv.Magnitude - 1) < 1e-6)))
-- caso normal (nao degenerado) continua correto
local n = CFrame.lookAt(Vector3.new(0, 0, 0), Vector3.new(10, 0, 0))
print(string.format("V117DEG normal_look=(%.0f,%.0f,%.0f)", n.LookVector.X, n.LookVector.Y, n.LookVector.Z))
