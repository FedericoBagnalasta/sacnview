# Starts sACNView in WSL and keeps the sACN port (UDP 5568) open only while the application runs.
# The application runs with normal permissions: only the firewall rule needs the administrator.
# See docs/avvio-windows.md. Keep this file ASCII only (Windows PowerShell 5.1).

param([int]$WaitPid = 0)   # internal use: set by the script itself for the administrator part

# ============ SETTINGS ============
$Command = '~/sacnview-build/sACNView'   # Linux command that starts sACNView
$Distro  = 'Ubuntu'
# Who can send sACN to WSL. LocalSubnet4 = the networks this PC is connected to at that moment
# (Wi-Fi or Ethernet). Devices with an address outside the PC network need e.g. '2.0.0.0/8'.
$Remote  = 'LocalSubnet4'
# ==================================

$ErrorActionPreference = 'Stop'
$rule  = 'sACN-WSL-In'
$wslId = '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}'

function Test-SacnRule { [bool](Get-NetFirewallHyperVRule -Name $rule -ErrorAction SilentlyContinue) }
function Clear-SacnRule { if (Test-SacnRule) { Remove-NetFirewallHyperVRule -Name $rule } }

# ---------- Administrator part (hidden window): opens the port, waits, closes it ----------
if ($WaitPid -gt 0) {
    try {
        Clear-SacnRule   # left over from a power loss
        New-NetFirewallHyperVRule -Name $rule -DisplayName 'sACN in WSL (UDP 5568) - temporary' `
            -Direction Inbound -VMCreatorId $wslId -Protocol UDP -LocalPorts 5568 `
            -RemoteAddresses $Remote -Action Allow | Out-Null
        Wait-Process -Id $WaitPid -ErrorAction SilentlyContinue
    }
    finally { Clear-SacnRule }
    exit 0
}

# ---------- Normal part: starts the application ----------
# One instance only: closing the first one would close the port of the second one too
$mutex = New-Object System.Threading.Mutex($false, 'Local\sACNView-WSL')
try { $free = $mutex.WaitOne(0) } catch [System.Threading.AbandonedMutexException] { $free = $true }
if (-not $free) {
    Write-Host 'sACNView e'' gia'' aperto con questo script.' -ForegroundColor Yellow
    Start-Sleep -Seconds 4
    exit 1
}

$mode = "$(& wsl.exe -d $Distro --exec wslinfo --networking-mode)".Trim()
if ($mode -ne 'mirrored') {
    Write-Host "Attenzione: la rete di WSL e' '$mode', non 'mirrored': sACN non raggiunge i dispositivi." -ForegroundColor Yellow
}

try {
    Start-Process powershell.exe -Verb RunAs -WindowStyle Hidden -ArgumentList `
        "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -WaitPid $PID"
    # The rule is checked for real: without it the application starts but receives nothing
    $limit = (Get-Date).AddSeconds(15)
    while (-not (Test-SacnRule) -and (Get-Date) -lt $limit) { Start-Sleep -Milliseconds 300 }
}
catch { Write-Host 'Conferma di amministratore non concessa.' -ForegroundColor Yellow }

if (Test-SacnRule) {
    Write-Host 'Porta sACN aperta. Si chiude da sola quando chiudi sACNView.' -ForegroundColor Green
}
else {
    Write-Host 'Porta sACN NON aperta: sACNView puo'' trasmettere, ma non ricevere.' -ForegroundColor Red
}

& wsl.exe -d $Distro --exec bash -lc $Command
$code = $LASTEXITCODE
if ($code -ne 0) {
    Write-Host "sACNView e' terminato con codice $code." -ForegroundColor Red
    Read-Host 'Premi INVIO per chiudere' | Out-Null
}
exit $code
