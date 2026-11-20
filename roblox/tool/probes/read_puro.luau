-- read_puro.luau — D2 (v1.38): leitura pura, sem escrita, com pid em cada linha.
print(string.format("READ pid=%s P=%s W=%s C=%s",
  tostring(hv1.pid), tostring(game.PlaceId),
  tostring(workspace and workspace.Name or "nil"),
  tostring(Color3.new(1, 0, 0).R)))
