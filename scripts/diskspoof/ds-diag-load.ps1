param()
"=== bcdedit testsigning ==="
bcdedit /enum | Select-String -Pattern 'testsigning|nointegritychecks'
""
"=== signature of loaded sys ==="
$sys = 'C:\Windows\system32\drivers\DiskSpoof.sys'
$sig = Get-AuthenticodeSignature $sys -ErrorAction SilentlyContinue
if ($sig) {
    "Status: $($sig.Status)"
    "Subject: $($sig.SignerCertificate.Subject)"
    "Thumbprint: $($sig.SignerCertificate.Thumbprint)"
} else { "No sig info" }
""
"=== file hashes ==="
Get-FileHash $sys -Algorithm SHA256 | Select-Object Algorithm, Hash
if (Test-Path '"$PSScriptRoot\..\..\src\build\out\DiskSpoof.sys') {
    Get-FileHash '"$PSScriptRoot\..\..\src\build\out\DiskSpoof.sys' -Algorithm SHA256 | Select-Object Algorithm, Hash
}
""
"=== System event log (last 5 DiskSpoof errors) ==="
Get-WinEvent -FilterHashtable @{LogName='System'; ID=7000,7001,7002,7003,7034,219} -MaxEvents 5 -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match 'DiskSpoof' } |
    Select-Object TimeCreated, Id, LevelDisplayName, @{N='Message';E={$_.Message -replace '`r`n',' ' -replace '\s+',' '}} |
    Format-List
