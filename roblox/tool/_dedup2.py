# v1.28b) O canônico (run_tests.sh) roda bridge e master no TOPO e cada caller os re-executa por dentro:
# medido native=60s, platform=58s, dedupe=38s contra bridge=22s e master=30s standalone -> ~133 s de
# re-execucao pura, que e' o que impede o canonico de caber no corte de 420 s do foreground. Com
# HV_CANONICAL=1 (exportado SO' por run_tests.sh) o caller pula a execucao aninhada e troca o ck() por
# sk(): a assercao "a ponte/o master seguem verdes" continua garantida pelo exit code do topo, o TOTAL
# da suite nao muda, e o comportamento STANDALONE fica igual.

REPO = r"C:\Users\Administrator\work\hv-1"

def patch(path, pairs):
    p = REPO + "\\roblox\\tool\\" + path
    s = open(p, encoding="utf-8", newline="").read()
    for old, new in pairs:
        assert old in s, (path, old[:60])
        s = s.replace(old, new, 1)
    open(p, "w", encoding="utf-8", newline="").write(s)
    print("ok:", path)

bridge_call = 'B9=$(bash roblox/tool/verify-bridge.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)'
master_call = 'BM=$(bash roblox/tool/verify-master.sh --no-build 2>&1 | grep -E "^TOTAL" | tail -1)'

def guard(call, label, var):
    return ('if [ -n "${HV_CANONICAL:-}" ]; then\n'
            '  %s=canonico_topo\n'
            '  sk "%s (HV_CANONICAL: o canonico ja checa no topo; execucao aninhada pulada)"\n'
            'else\n'
            '  %s\n'
            'fi' % (var, label, call))

patch("verify-master.sh", [(bridge_call, guard(bridge_call, "gate v1.9 (ponte) segue verde", "B9"))])
patch("verify-native.sh", [
    (bridge_call, guard(bridge_call, "gate v1.9 (ponte) segue verde", "B9")),
    (master_call, guard(master_call, "gate v1.10 (orquestrador) segue verde", "BM")),
])
patch("verify-platform.sh", [
    (bridge_call, guard(bridge_call, "gate v1.9 (ponte) segue verde", "B9")),
    (master_call, guard(master_call, "gate v1.10 (orquestrador) segue verde", "BM")),
])
patch("verify-dedupe.sh", [(master_call, guard(master_call, "gate v1.10 (reconciler/orquestrador) segue verde", "BM"))])

p = REPO + "\\scripts\\run_tests.sh"
s = open(p, encoding="utf-8", newline="").read()
old = 'NB=""\n[ "${1:-}" = "--no-build" ] && NB="--no-build"'
new = ('NB=""\n[ "${1:-}" = "--no-build" ] && NB="--no-build"\n'
       '# v1.28b: marca a rodada canonica. Os callers que re-executam verify-bridge/master (master,\n'
       '# native, platform, dedupe) pulam a execucao aninhada: medido ~133 s de duplicacao pura, e a\n'
       '# assercao correspondente e coberta pelo exit code do topo daqui. Standalone: comportamento igual.\n'
       'export HV_CANONICAL=1')
assert old in s
s = s.replace(old, new, 1)
open(p, "w", encoding="utf-8", newline="").write(s)
print("ok: scripts/run_tests.sh (export HV_CANONICAL=1)")
