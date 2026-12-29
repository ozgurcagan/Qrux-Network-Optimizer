# Gercek bir Windows'ta calisir ve ayar degistirir. Kendi bilgisayarinda degil, GitHub Actions'ta kullan.
param([string]$Exe = ".\QruxNetworkOptimizer.exe")
$ErrorActionPreference = "Stop"
trap { Write-Host "::error::satir $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message -replace '\r?\n', ' ')"; exit 1 }
if (-not $env:GITHUB_ACTIONS) { throw "Bu test yalniz GitHub Actions icin." }

$profileKey = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile"
$gamesKey = "$profileKey\Tasks\Games"
$qosKey = "HKLM:\SOFTWARE\Policies\Microsoft\Windows\Psched"
$backupKey = "HKLM:\SOFTWARE\QruxNetworkOptimizer"
# Get-NetIPConfiguration, ayni adli iki sanal karti olan makinelerde hata veriyor.
$adapters = @(Get-NetRoute -DestinationPrefix "0.0.0.0/0" | Select-Object -ExpandProperty InterfaceIndex -Unique |
    ForEach-Object { Get-NetAdapter -InterfaceIndex $_ } | Where-Object Status -eq "Up")
$passed = 0

function Value($key, $name) {
    if (-not (Test-Path $key)) { return "anahtar yok" }
    $item = Get-ItemProperty $key
    if ($item.PSObject.Properties.Name -notcontains $name) { return "yok" }
    return [string]$item.$name
}

function Snapshot {
    $lines = @(
        "throttling=$(Value $profileKey NetworkThrottlingIndex)"
        "responsiveness=$(Value $profileKey SystemResponsiveness)"
        "games=$(Value $gamesKey Priority)"
        "qos=$(Value $qosKey NonBestEffortLimit)"
    )
    foreach ($name in "DiagTrack", "WSearch") {
        $service = Get-CimInstance Win32_Service -Filter "Name='$name'"
        if ($service) { $lines += "$name=$($service.StartMode),$($service.DelayedAutoStart),$($service.State)" }
        else { $lines += "$name=yok" }
    }
    foreach ($a in $adapters) {
        $key = "HKLM:\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces\$($a.InterfaceGuid)"
        $dns = Value $key NameServer
        if ($dns -eq "yok") { $dns = "" }
        $lines += "dns=$dns"
    }
    return ($lines -join "; ")
}

function Check($what, $actual, $expected) {
    if ($actual -ne $expected) {
        Write-Host "::error::$what | beklenen: $expected | gelen: $actual"
        exit 1
    }
    $script:passed++
    Write-Host "gecti: $what"
}

function Run($option) {
    & $Exe $option | Out-Host
    return $LASTEXITCODE
}

if ($adapters.Count -eq 0) { throw "Ag karti bulunamadi." }
$first = Snapshot
Write-Host "Baslangic: $first"

# 1. Temiz bilgisayar: uygula, geri al, her sey ayni mi?
Check "ag ayarlari cikis kodu" (Run "--network") 0
Check "sistem ayarlari cikis kodu" (Run "--system") 0
Check "throttling" (Value $profileKey NetworkThrottlingIndex) "4294967295"
Check "responsiveness" (Value $profileKey SystemResponsiveness) "10"
Check "oyun onceligi" (Value $gamesKey Priority) "6"
Check "qos" (Value $qosKey NonBestEffortLimit) "0"
Check "dns" ((Get-DnsClientServerAddress -InterfaceIndex $adapters[0].InterfaceIndex -AddressFamily IPv4).ServerAddresses -join ",") "1.1.1.1,1.0.0.1"
foreach ($name in "DiagTrack", "WSearch") {
    $service = Get-CimInstance Win32_Service -Filter "Name='$name'"
    if ($service) { Check "$name kapali" $service.StartMode "Disabled" }
}
Check "geri alma cikis kodu" (Run "--undo") 0
Check "temiz bilgisayar eski haline dondu" (Snapshot) $first
Check "yedek temizlendi" (Test-Path $backupKey) $false

# 2. Kullanicinin kendi ayarlari var, secenekler iki kez calisiyor.
Set-ItemProperty $profileKey NetworkThrottlingIndex 25 -Type DWord
Set-ItemProperty $profileKey SystemResponsiveness 30 -Type DWord
Set-ItemProperty $gamesKey Priority 3 -Type DWord
New-Item $qosKey -Force | Out-Null
Set-ItemProperty $qosKey NonBestEffortLimit 15 -Type DWord
Set-DnsClientServerAddress -InterfaceIndex $adapters[0].InterfaceIndex -ServerAddresses "8.8.8.8", "8.8.4.4"
Set-Service DiagTrack -StartupType Automatic
Set-Service WSearch -StartupType AutomaticDelayedStart
Start-Service DiagTrack, WSearch
$custom = Snapshot
Check "servisler testten once calisiyor" ($custom -match "DiagTrack=Auto,False,Running; WSearch=Auto,True,Running") $true
Write-Host "Ozel ayarlar: $custom"
foreach ($i in 1, 2) {
    Check "ag, $i. kez" (Run "--network") 0
    Check "sistem, $i. kez" (Run "--system") 0
}
Check "servisler kapandi" ((Snapshot) -match "DiagTrack=Disabled,\w+,Stopped; WSearch=Disabled,\w+,Stopped") $true
Check "ozel ayarlar degisti" ((Snapshot) -match "throttling=4294967295; responsiveness=10; games=6; qos=0;") $true
Check "geri alma" (Run "--undo") 0
Check "ozel ayarlar geri geldi" (Snapshot) $custom

# 3. Yedek yokken geri alma hicbir seye dokunmaz.
Check "yedeksiz geri alma" (Run "--undo") 0
Check "yedeksiz geri alma degistirmedi" (Snapshot) $custom

# 4. Windows varsayilanlari.
Check "varsayilanlar" (Run "--defaults") 0
Check "varsayilan throttling" (Value $profileKey NetworkThrottlingIndex) "10"
Check "varsayilan responsiveness" (Value $profileKey SystemResponsiveness) "20"
Check "varsayilan oyun onceligi" (Value $gamesKey Priority) "2"
Check "varsayilan qos" (Test-Path $qosKey) $false
Check "durum" (Run "--status") 0
Check "bilinmeyen secenek" (Run "--yok") 2

Write-Host "::notice::Windows testi gecti: $passed kontrol. Ozel ayarlar: $custom"
exit 0
