$sys = 'C:\Windows\system32\drivers\DiskSpoof.sys'
$signtool = 'C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c\bin\10.0.28000.0\x64\signtool.exe'

# Usa machine store (/sm) com o cert HvStackTest original
& $signtool sign /sm /s My /sha1 4B96F2340E6B34C5C14C63F79C74B5AF98450F08 /fd SHA256 /t http://timestamp.digicert.com "$sys" 2>&1
Write-Host "signtool exit=$LASTEXITCODE"
$sig = Get-AuthenticodeSignature "$sys"
Write-Host "Status=$($sig.Status) Subject=$($sig.SignerCertificate.Subject)"
