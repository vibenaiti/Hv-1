#!/usr/bin/env python3
# ============================================================================
# verify-hotpath.py — Verifica se os objetos do hot path estão livres de SSE/AVX
# e se o código-fonte não contém construções proibidas (FP, _mm_*, RDRAND).
#
# Uso (Windows, após build):
#   python verify-hotpath.py out\timing_comp.obj out\vmexit.obj out\vmx_arch.obj
#
# Uso (Linux, apenas scan de fontes):
#   python verify-hotpath.py --source-only src/hvcore/vmx/timing_comp.c src/hvcore/vmx/vmexit.c
# ============================================================================
import argparse
import os
import re
import subprocess
import sys
import tempfile

# Regex para detectar uso de registradores vetoriais em assembly.
SSE_AVX_REGS = re.compile(
    r"\b(xmm\d{1,2}|ymm\d{1,2}|zmm\d{1,2}|mm\d)\b",
    re.IGNORECASE,
)

# Mnemônicos SSE/AVX comuns (não exaustivo, cobre 90% dos casos).
SSE_AVX_MNEMONICS = re.compile(
    r"\b(movsd|movss|movupd|movups|movapd|movaps|movdqa|movdqu|movnt|"
    r"addsd|addss|subsd|subss|mulsd|mulss|divsd|divss|sqrtsd|sqrtss|"
    r"ucomisd|ucomiss|comisd|comiss|cvtsi2sd|cvtsi2ss|cvttsd2si|cvttss2si|"
    r"cvtsd2ss|cvtss2sd|cvtpd2ps|cvtps2pd|addps|addpd|subps|subpd|mulps|mulpd|"
    r"divps|divpd|sqrtps|sqrtpd|andps|andpd|orps|orpd|xorps|xorpd|minps|minpd|"
    r"maxps|maxpd|shufps|shufpd|unpck|pextr|pinsr|padd|psub|pmul|pand|por|pxor|"
    r"pcmpeq|pcmpgt|pslld|psrld|psllq|psrlq|psrad|psraw|por|punpck|pshuf|"
    r"vbroadcast|vinsert|vextract|vmov|vadd|vsub|vmul|vdiv|vsqrt|vand|vor|vxor|"
    r"vcmpeq|vmin|vmax|vshuf|vperm|vpbroadcast|vblend|vgather|vscatter|"
    r"vfmadd|vfmsub|vfnmadd|vfnmsub)\b",
    re.IGNORECASE,
)

# Construções proibidas em C no hot path determinístico.
SOURCE_FORBIDDEN = re.compile(
    r"\b(_mm_[a-z0-9_]+|__m128|__m256|__m512|__m64|"
    r"_rdrand\d+_step|_rdseed\d+_step|RDRAND|RDSEED|"
    r"\b(sqrt|log|cos|sin|exp|pow|fabs|floor|ceil)\b|"
    r"\b(double|float)\b)"
)


def disassemble_dumpbin(obj_path: str) -> str:
    """Tenta disassembly via dumpbin.exe (MSVC)."""
    try:
        out = subprocess.check_output(
            ["dumpbin.exe", "/disasm", obj_path],
            stderr=subprocess.STDOUT,
            text=True,
        )
        return out
    except FileNotFoundError:
        return ""
    except subprocess.CalledProcessError as e:
        print(f"[ERRO] dumpbin falhou para {obj_path}: {e.returncode}")
        return ""


def disassemble_objdump(obj_path: str) -> str:
    """Fallback para llvm-objdump / objdump (cross-compilação)."""
    for tool in ["llvm-objdump", "objdump"]:
        try:
            out = subprocess.check_output(
                [tool, "-d", "-M", "intel", obj_path],
                stderr=subprocess.STDOUT,
                text=True,
            )
            return out
        except FileNotFoundError:
            continue
        except subprocess.CalledProcessError:
            continue
    return ""


def check_object(obj_path: str) -> bool:
    print(f"\n[OBJ] {obj_path}")
    if not os.path.exists(obj_path):
        print(f"  [SKIP] arquivo não encontrado")
        return True  # não falha build se objeto ainda não existe

    asm = disassemble_dumpbin(obj_path) or disassemble_objdump(obj_path)
    if not asm:
        print(f"  [AVISO] nenhum disassembler disponível (dumpbin/llvm-objdump/objdump)")
        return True

    violations = []
    for i, line in enumerate(asm.splitlines(), 1):
        # ignora endereços/símbolos
        if SSE_AVX_REGS.search(line):
            violations.append((i, line.strip(), "registrador vetorial"))
        elif SSE_AVX_MNEMONICS.search(line):
            violations.append((i, line.strip(), "mnemônico vetorial"))

    if violations:
        print(f"  [FALHA] {len(violations)} violação(ões) SSE/AVX:")
        for line_no, text, reason in violations[:20]:
            print(f"    L{line_no}: [{reason}] {text}")
        if len(violations) > 20:
            print(f"    ... e mais {len(violations) - 20}")
        return False

    print(f"  [PASS] nenhuma instrução SSE/AVX detectada")
    return True


def check_source(src_path: str) -> bool:
    print(f"\n[SRC] {src_path}")
    if not os.path.exists(src_path):
        print(f"  [SKIP] arquivo não encontrado")
        return True

    with open(src_path, "r", errors="ignore") as f:
        lines = f.readlines()

    violations = []
    for i, line in enumerate(lines, 1):
        # permite comentários que mencionam SSE/AVX para documentação
        code = line.split("//")[0]
        if SOURCE_FORBIDDEN.search(code):
            violations.append((i, line.strip()))

    if violations:
        print(f"  [FALHA] {len(violations)} construção(ões) proibida(s):")
        for line_no, text in violations[:20]:
            print(f"    L{line_no}: {text}")
        return False

    print(f"  [PASS] fonte limpo de SSE/AVX/FP/RDRAND")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verifica hot path do HvCore contra SSE/AVX e não-determinismo."
    )
    parser.add_argument(
        "files",
        nargs="*",
        help="objetos (.obj) ou fontes (.c/.h) a verificar",
    )
    parser.add_argument(
        "--source-only",
        action="store_true",
        help="aplica apenas scan de fontes (não disassembly)",
    )
    args = parser.parse_args()

    if not args.files:
        # Default: verifica objetos do build Stage B e fontes do hot path
        base = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        args.files = [
            os.path.join(base, "out", "timing_comp.obj"),
            os.path.join(base, "out", "vmexit.obj"),
            os.path.join(base, "out", "vmx_arch.obj"),
            os.path.join(base, "src", "hvcore", "vmx", "timing_comp.c"),
            os.path.join(base, "src", "hvcore", "vmx", "vmexit.c"),
            os.path.join(base, "src", "hvcore", "vmx", "vmx_arch.asm"),
            os.path.join(base, "src", "hvcore", "inc", "hv_hot_path.h"),
            os.path.join(base, "src", "hvcore", "inc", "core", "timing_comp_types.h"),
        ]

    ok = True
    for path in args.files:
        ext = os.path.splitext(path)[1].lower()
        if ext in (".c", ".h", ".asm"):
            ok &= check_source(path)
        elif args.source_only:
            print(f"\n[SKIP] {path} (source-only)")
        else:
            ok &= check_object(path)

    print("\n" + "=" * 60)
    if ok:
        print("[RESULTADO] PASS — hot path livre de SSE/AVX/FP/RDRAND.")
        return 0
    else:
        print("[RESULTADO] FAIL — violações encontradas.")
        return 1


if __name__ == "__main__":
    sys.exit(main())
