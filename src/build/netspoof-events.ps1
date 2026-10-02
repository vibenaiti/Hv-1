Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=(Get-Date).AddHours(-2)} -MaxEvents 400 -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match 'NetSpoof|netspoof' -or $_.ProviderName -match 'NDIS|Service Control' } |
    Select-Object -First 25 TimeCreated, ProviderName, Id, LevelDisplayName, Message |
    Format-List
