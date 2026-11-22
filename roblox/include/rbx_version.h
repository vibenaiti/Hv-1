// rbx_version.h — identidade da release num UNICO lugar.
//
// Por que este arquivo existe: `rbx_core.h` carrega lua.h/lualib.h e nao pode ser incluido por quem
// compila sem o Luau (o driver `hv_dr.exe`, por exemplo). Com o literal de versao dentro do
// rbx_core.h, o driver ficou preso em "1.8" enquanto o produto andava (medido: `hv_dr --version`
// imprimia 1.8 na bancada do v1.11). Aqui nao ha' dependencia nenhuma, entao o driver e o host
// reportam a MESMA versao.
#pragma once

#define RBX_EXECUTOR         "HV-2"
#define RBX_EXECUTOR_VERSION "1.63"   // release do produto (v1.63 E4 = bancada: alvo descartavel, cenarios, paridade; v1.27 = "cands=0 era o Toolhelp + SEH registrado; DllMain roda e falta")
#define RBX_CLI_VERSION      "1.63"
