# Offsets Roblox (pin por versão do client)

Fonte: https://offsets.imtheo.lol/version-<build>/offsetshex.json (dump RbxDumperV2 2.2.4).
Build usada na 1.0 e na 2.0: version-5a21b87bbc2641cf (0.745.0.7451137).
Dump local: `offsets-version-5a21b87bbc2641cf.json`.

## Fonte única no código

A partir da 2.0 todos os offsets vivem em `include/rbx_offsets.h`. UI, CLI (`mo-rbx.c`) e
módulos incluem o mesmo header — a 1.0 repetia 36 `#define` em três arquivos.

## Convenções validadas empiricamente
- Cadeia: base+FakeDataModel::Pointer(0x8d06600) → FDM+0x1f8 = DataModel real.
- Children: arr=read(inst+0x70) → start=read(arr) end=read(arr+8); stride 8 bytes.
- Nome: inst+0x68 = PONTEIRO p/ NameContainer; std::string no NC+0x0 (SSO cap 0xF).
- ClassName: inst+0x18 → ClassDescriptor; +0x8 → string.
- Humanoid: WalkSpeed 0x1c4 (float) + WalkspeedCheck 0x39c (escrever ambos!).
- Part→Primitive: BasePart+0x178; Primitive::Position 0xd4 (vec3 float).
- Camera: Workspace+0x4a0 → Camera; ViewportSize 0x2c4 (2 floats); FOV 0x128.
- VisualEngine: base+0x879a218; ViewMatrix 0x1b0 (W2S).

## Pontos de atenção mecânicos (medidos)

- Leitura física é **all-or-nothing** por página: uma página ausente falha o read inteiro.
  `rbx::mem_read` devolve `false` e nenhum dado é preenchido — nunca zero falso.
- `std::string` no MSVC é SSO com `cap >= 16` indicando ponteiro; `read_str` valida
  `len <= 512` e `is_ptr(ptr)` antes de seguir o ponteiro.
- `Position` e `Velocity` vêm de `Primitive` (`OFF_PART_PRIM → OFF_PRIM_POS/VEL`), não da
  BasePart: escrever na BasePart não move nada.
- Build do client mudou → recalibrar antes de qualquer release (offset antigo produz
  leitura válida de endereço errado, que é pior que leitura falha).