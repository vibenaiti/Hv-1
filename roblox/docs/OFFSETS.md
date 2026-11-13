# Offsets Roblox (pin por versão do client)

Fonte: https://offsets.imtheo.lol/version-<build>/offsetshex.json (dump RbxDumperV2).
Dumps versionados em `docs/`:

| Build | Client | Dump | Arquivo |
|---|---|---|---|
| version-4ea8e85481e34f46 | 0.747.0.7471481 (Fishstrap) | 394 offsets, 08:13 10/11/2026 | `offsets-version-4ea8e85481e34f46.json` |
| version-5a21b87bbc2641cf | 0.745.0.7451137 | 392 offsets, 26/10/2026 | `offsets-version-5a21b87bbc2641cf.json` |

## Fonte única no código

Todos os offsets vivem em `include/rbx_offsets.h`. UI, CLI (`mo-rbx.c`) e módulos incluem o
mesmo header — a 1.0 repetia 36 `#define` em três arquivos (defeito corrigido na 2.0).

## Diff 0.745 -> 0.747 (só o que o produto usa)

| Símbolo | 0.745 | 0.747 |
|---|---|---|
| OFF_FDM_PTR (FakeDataModel::Pointer) | 0x8d06600 | **0x8f8e968** |
| OFF_DM_PLACEID | 0x180 | **0x1a0** |
| OFF_DM_GAMEID | 0x178 | **0x198** |
| OFF_DM_CREATORID | 0x170 | **0x190** |
| OFF_DM_WORKSPACE | 0x148 | **0x168** |
| OFF_DM_SERVERIP | 0x570 | **0x5a0** |
| OFF_HUM_MAXHEALTH | 0x19c | **0x1a0** |
| OFF_HUM_WALKSPEED | 0x1c4 | **0x1c8** |
| OFF_HUM_JUMPPOWER | 0x198 | **0x19c** |
| OFF_HUM_JUMPHEIGHT | 0x194 | **0x198** |
| OFF_HUM_WSCHECK | 0x39c | **0x3a4** |
| OFF_VE_PTR (VisualEngine) | 0x879a218 | **0x8a11808** |
| OFF_TS_PTR (TaskScheduler) | 0x8c9d698 | **0x8f1e408** |
| OFF_GUI_VISIBLE | 0x575 | **0x72d** |
| OFF_GUI_TEXT | 0xe08 | **0xa30** |
| OFF_GUI_ENABLED | 0x48c | **0x40d** |
| OFF_SCR_BC_PTR (ModuleScript::ByteCode) | 0x10 (chutado, não vinha do dump) | **0x120** |

Sem mudança: `FakeDataModel.RealDataModel` 0x1f8; `Instance` (Name 0x68, ChildrenStart 0x70,
ChildrenEnd 0x8, Parent 0x60, ClassDescriptor 0x18); `Player` (LocalPlayer 0x118, UserId 0xb8,
DisplayName 0x120, ModelInstance 0x2a0, Team 0x2e0); `Humanoid.Health` 0x184;
`BasePart.Primitive` 0x178; `Primitive` Position 0xd4 / AssemblyLinearVelocity 0xe0 /
Size 0x1c4 / Flags 0x1be; `Workspace.CurrentCamera` 0x4a0; `Camera` 0xe4/0xc0/0x2c4/0x128;
`VisualEngine.ViewMatrix` 0x1b0.

## Evidência da recalibração (client 0.747, em partida)

`mo-rbx.exe 0 probe` na bancada:

```
attach: cr3=0x4B3095000 peb=0x4B5A384000 base=0x7FF772EE0000 size=0x94C2000
DM=0x1CFDA21F2C0 PlaceId=137629355240872 GameId=10768652372
ServerIP=128.116.54.33|57818 JobId=9fd5c789-7d30-41e9-8ef8-22b007aa4aea
Workspace=0x1CFD36778D0
Players=0x1CFDC8E00D0
LocalPlayer=0x1CFC19330D0
LocalName=Massachusetz_pt UserId=4960247074 Character=0x1D6BABF00F0
HRP pos = -33.84 3.48 -1435.29
Health=319.0 WalkSpeed=18.50 JumpPower=50.00
```

Posição/JobId/PID são transientes por sessão; Health 319 e WalkSpeed 18.50 são coerentes com
o estado do jogo naquele momento (stats alterados), não com default do client.

## Convenções validadas empiricamente
- Cadeia: base + FakeDataModel::Pointer -> FDM + 0x1f8 = DataModel real.
- Children: arr=read(inst+0x70) -> start=read(arr) end=read(arr+8); stride 8 bytes.
- Nome: inst+0x68 = PONTEIRO p/ NameContainer; std::string no NC+0x0 (SSO cap 0xF).
- ClassName: inst+0x18 -> ClassDescriptor; +0x8 -> string.
- Humanoid: WalkSpeed + WalkspeedCheck devem ser escritos juntos (divergência = kick 268).
- Part->Primitive: BasePart+0x178; Primitive::Position 0xd4 (vec3 float).
- Camera: Workspace+0x4a0 -> Camera; ViewportSize 0x2c4 (2 floats); FOV 0x128.
- VisualEngine: base + OFF_VE_PTR; ViewMatrix 0x1b0 (W2S).

## Pontos de atenção mecânicos (medidos)

- Leitura física é **all-or-nothing** por página: uma página ausente falha o read inteiro.
  `rbx::mem_read` devolve `false` e nenhum dado é preenchido — nunca zero falso.
- `std::string` no MSVC é SSO com `cap >= 16` indicando ponteiro; `read_str` valida
  `len <= 512` e `is_ptr(ptr)` antes de seguir o ponteiro.
- `Position` e `Velocity` vêm de `Primitive`, não da BasePart: escrever na BasePart não move.
- `OFF_GUI_ABSSIZE` (0xfc) não consta no dump 0.747 (`Size = 0x0`): pendente de verificação
  in-game com uma GUI real.
- `OFF_SCR_BC_SZ` (tamanho do blob de bytecode) continua sendo sonda local, não vem do dump.
- Build do client mudou -> recalibrar antes de qualquer release (offset antigo produz leitura
  válida de endereço errado, que é pior que leitura falha).
