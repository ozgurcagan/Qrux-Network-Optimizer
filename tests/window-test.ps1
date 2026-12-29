# Pencereyi acar, dugmelere basar ve kayit defterini kontrol eder. Yalniz GitHub Actions icin.
param([string]$Exe = ".\QruxNetworkOptimizer.exe")
$ErrorActionPreference = "Stop"
trap { Write-Host "::error::satir $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message -replace '\r?\n', ' ')"; exit 1 }
if (-not $env:GITHUB_ACTIONS) { throw "Bu test yalniz GitHub Actions icin." }

Add-Type @"
using System; using System.Runtime.InteropServices; using System.Text;
public static class Win {
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr w, int id);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr w);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr w, uint m, IntPtr a, IntPtr b);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr w, StringBuilder s, int n);
}
"@
$ids = @{ Throttling = 100; Dns = 102; Responsiveness = 103; Telemetry = 105; Apply = 200; Restore = 201; Ping = 202; Language = 203 }
$key = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile"
$passed = 0

function Check($what, $actual, $expected) {
    if ("$actual" -ne "$expected") { Write-Host "::error::$what | beklenen: $expected | gelen: $actual"; exit 1 }
    $script:passed++
    Write-Host "gecti: $what"
}
function Control($name) { return [Win]::GetDlgItem($script:window, $ids[$name]) }
function Enabled($name) { return [Win]::IsWindowEnabled((Control $name)) }
function Click($name) { [void][Win]::PostMessage((Control $name), 0xF5, [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Milliseconds 400 }
function Text($name) { $s = New-Object System.Text.StringBuilder 256; [void][Win]::GetWindowText((Control $name), $s, 256); return $s.ToString() }
function WaitIdle { for ($i = 0; $i -lt 160; $i++) { if (Enabled Ping) { return }; Start-Sleep -Milliseconds 250 }; throw "Pencere isi bitirmedi." }

Set-ItemProperty $key NetworkThrottlingIndex 25 -Type DWord
Set-ItemProperty $key SystemResponsiveness 30 -Type DWord
Set-Service DiagTrack -StartupType Automatic
Start-Service DiagTrack
$index = (Get-NetIPConfiguration | Where-Object { $_.IPv4DefaultGateway })[0].InterfaceIndex
function Dns { return (Get-DnsClientServerAddress -InterfaceIndex $index -AddressFamily IPv4).ServerAddresses -join "," }
$dns = Dns

$process = Start-Process $Exe -PassThru
$window = [IntPtr]::Zero
for ($i = 0; $i -lt 60 -and $window -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 250; $window = [Win]::FindWindow("QruxNetworkOptimizer", "Qrux Network Optimizer") }
Check "pencere acildi" ($window -ne [IntPtr]::Zero) $true
Check "degisiklik yokken Uygula kapali" (Enabled Apply) $false

foreach ($name in "Throttling", "Dns", "Responsiveness", "Telemetry") { Click $name }
Check "Uygula acildi" (Enabled Apply) $true
Check "bekleyen degisiklik sayisi" ((Text Apply) -match "4") $true
Check "Uygula'dan once degismedi" (Get-ItemProperty $key).NetworkThrottlingIndex 25
Click Apply; WaitIdle
Check "sinir kalkti" (Get-ItemProperty $key).NetworkThrottlingIndex 4294967295
Check "islemci payi" (Get-ItemProperty $key).SystemResponsiveness 10
Check "dns" (Dns) "1.1.1.1,1.0.0.1"
Check "telemetri durdu" (Get-Service DiagTrack).Status "Stopped"

Click Responsiveness; Click Apply; WaitIdle
Check "tek ayar geri geldi" (Get-ItemProperty $key).SystemResponsiveness 30
Check "digerleri kaldi" (Get-ItemProperty $key).NetworkThrottlingIndex 4294967295

$before = Text Language
Click Language
Check "dil degisti" ((Text Language) -ne $before) $true
Click Ping; WaitIdle
Click Restore; WaitIdle
Check "sinir geri geldi" (Get-ItemProperty $key).NetworkThrottlingIndex 25
Check "dns geri geldi" (Dns) $dns
Check "telemetri calisiyor" (Get-Service DiagTrack).Status "Running"
Check "yedek temizlendi" (Test-Path "HKLM:\SOFTWARE\QruxNetworkOptimizer") $false
Check "Eski haline dondur kapandi" (Enabled Restore) $false

[void][Win]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
Check "pencere kapandi" ($process.WaitForExit(10000)) $true
Check "cikis kodu" $process.ExitCode 0
$ping = & $Exe --ping | Out-String
Write-Host "::notice::Pencere testi gecti: $passed kontrol. Ping ciktisi: $($ping.Trim())"
exit 0
