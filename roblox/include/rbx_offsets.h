// rbx_offsets.h — offsets Roblox pinados por build do client (ver docs/OFFSETS.md).
// Um unico ponto de verdade: UI, CLI e modulos incluem este header.
//
// Build atual: version-4ea8e85481e34f46 (client 0.747.0.7471481, Fishstrap)
// Dump: offsets.imtheo.lol, RbxDumperV2, 394 offsets, dumpado 08:13 10/11/2026.
// Dump anterior (0.745.0.7451137 / 5a21b87bbc2641cf) mantido em docs/ para diff.
#pragma once

// --- cadeia do DataModel ---
#define OFF_FDM_PTR         0x8f8e968
#define OFF_FDM_REALDM      0x1f8

// --- DataModel ---
#define OFF_DM_PLACEID      0x1a0
#define OFF_DM_GAMEID       0x198
#define OFF_DM_CREATORID    0x190
#define OFF_DM_WORKSPACE    0x168
#define OFF_DM_SERVERIP     0x5a0
#define OFF_DM_JOBID        0x108
#define OFF_DM_SCRCTX       0x440

// --- Instance ---
#define OFF_INST_PARENT     0x60
#define OFF_INST_NAME       0x68
#define OFF_INST_CHILDREN   0x70
#define OFF_INST_CHILD_END  0x8
#define OFF_INST_CLASSDESC  0x18
#define OFF_CLASSDESC_NAME  0x8

// --- Player ---
#define OFF_PLAYERS_LOCAL   0x118
#define OFF_PLAYER_CHAR     0x2a0   // Player::ModelInstance
#define OFF_PLAYER_USERID   0xb8
#define OFF_PLAYER_DISPNAME 0x120
#define OFF_PLAYER_TEAM     0x2e0
#define OFF_PLAYER_TEAMCOLOR 0x3b8

// --- BasePart / Primitive ---
#define OFF_PART_PRIM       0x178
#define OFF_PRIM_POS        0xd4
#define OFF_PRIM_VEL        0xe0
#define OFF_PRIM_ROT        0xb0
#define OFF_PRIM_SIZE       0x1c4
#define OFF_PRIM_FLAGS      0x1be

// --- Humanoid (WalkSpeed e WalkspeedCheck tem de ser escritos juntos) ---
#define OFF_HUM_HEALTH      0x184
#define OFF_HUM_MAXHEALTH   0x1a0
#define OFF_HUM_WALKSPEED   0x1c8
#define OFF_HUM_JUMPPOWER   0x19c
#define OFF_HUM_JUMPHEIGHT  0x198
#define OFF_HUM_WSCHECK     0x3a4

// --- Camera / VisualEngine (W2S) ---
#define OFF_WS_CAMERA       0x4a0
#define OFF_CAM_POS         0xe4
#define OFF_CAM_ROT         0xc0
#define OFF_CAM_VIEWPORT    0x2c4
#define OFF_CAM_FOV         0x128
#define OFF_VE_PTR          0x8a11808
#define OFF_VE_VIEWMATRIX   0x1b0
#define OFF_VE_DIMS         0xb10

// --- TaskScheduler (fps unlock) ---
#define OFF_TS_PTR          0x8f1e408
#define OFF_TS_JOBS_START   0xc8
#define OFF_TS_JOBS_END     0xd0
#define OFF_TS_MAXFPS       0xb0

// --- GuiObject (leitura de GUI do jogo) ---
#define OFF_GUI_VISIBLE     0x72d
#define OFF_GUI_TEXT        0xa30
#define OFF_GUI_ENABLED     0x40d
#define OFF_GUI_ABSPOS      0xf4
// AbsoluteSize nao consta no dump desta build (Size=0x0); valor do 0.745 mantido
// e marcado como pendente de verificacao in-game.
#define OFF_GUI_ABSSIZE     0xfc

// --- Scripts (bytecode/hash de ModuleScript) ---
#define OFF_SCR_BC_PTR      0x120
#define OFF_SCR_HASH        0x348
#define OFF_SCR_GUID        0xb8
#define OFF_CAM_VIEWPORTSIZE 0x2c4
#define OFF_MODEL_PRIMARY    0x240
