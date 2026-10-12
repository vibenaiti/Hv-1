$paths = @(
    'C:\hv\src\build\out-exp0\DiskSpoof.sys',
    'C:\hv\src\build\out-exp1\DiskSpoof.sys',
    'C:\Users\Administrator\Documents\kimi\tasks\2026-10-08\20-32-48-09dee133\Hv-1\src\build\out\DiskSpoof.sys',
    'C:\Windows\system32\drivers\DiskSpoof.sys'
)
$rows = foreach ($p in $paths) {
    if (Test-Path $p) {
        $s = Get-AuthenticodeSignature $p -ErrorAction SilentlyContinue
        $h = Get-FileHash $p -Algorithm SHA256
        [PSCustomObject]@{
            Path = $p
            Size = (Get-Item $p).Length
            Hash = $h.Hash.Substring(0,16)
            Status = $s.Status
            Subject = if ($s.SignerCertificate) { $s.SignerCertificate.Subject } else { 'n/a' }
        }
    } else {
        [PSCustomObject]@{ Path = $p; Size = 'MISSING'; Hash = '-'; Status = '-'; Subject = '-' }
    }
}
$rows | Format-Table -AutoSize
