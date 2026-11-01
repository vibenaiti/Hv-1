# Offsets Roblox (pin por versão do client)

Fonte: https://offsets.imtheo.lol/version-<build>/offsetshex.json (dump RbxDumperV2).
Build usada na 1.0: version-5a21b87bbc2641cf (0.745.0.7451137).

## Convenções validadas empiricamente
- Cadeia: base+FakeDataModel::Pointer(0x8d06600) → FDM+0x1f8 = DataModel real.
- Children: arr=read(inst+0x70) → start=read(arr) end=read(arr+8); stride 8 bytes.
- Nome: inst+0x68 = PONTEIRO p/ NameContainer; std::string no NC+0x0 (SSO cap 0xF).
- ClassName: inst+0x18 → ClassDescriptor; +0x8 → string.
- Humanoid: WalkSpeed 0x1c4 (float) + WalkspeedCheck 0x39c (escrever ambos!).
- Part→Primitive: BasePart+0x178; Primitive::Position 0xd4 (vec3 float).
- Camera: Workspace+0x4a0 → Camera; ViewportSize 0x2c4 (2 floats); FOV 0x128.
- VisualEngine: base+0x879a218; ViewMatrix 0x1b0 (W2S futuro).
