@echo off
REM ==========================================================================
REM gate-stageB.cmd — Gate de seguranca de strings (bloqueia a classe de bug
REM do DsTrace: literais de log/I-O de arquivo em driver de caminho critico).
REM Uso: gate-stageB.cmd <arquivo.sys>   — exit 1 = REPROVADO
REM ==========================================================================
setlocal
set F=%~1
if not exist "%F%" ( echo [GATE][ERRO] arquivo nao existe: %F% & exit /b 1 )

powershell -NoProfile -Command "$b=[IO.File]::ReadAllBytes('%F%'); $bad=@('ds-trace','hv\logs','.log','ZwCreateFile','ZwWriteFile'); $hit=$false; foreach($p in $bad){ $a=[Text.Encoding]::ASCII.GetBytes($p); $u=[Text.Encoding]::Unicode.GetBytes($p); foreach($pat in @($a,$u)){ for($i=0;$i -le $b.Length-$pat.Length;$i++){ $m=$true; for($j=0;$j -lt $pat.Length;$j++){ if($b[$i+$j] -ne $pat[$j]){$m=$false;break} }; if($m){ Write-Host ('[GATE][FALHA] literal proibido: ' + $p); $hit=$true; break } } } }; if($hit){ exit 1 } else { Write-Host '[GATE][OK] sem literais de I/O de arquivo' }"
if errorlevel 1 ( echo [GATE] REPROVADO & exit /b 1 )
echo [GATE] APROVADO: %F%
endlocal & exit /b 0
