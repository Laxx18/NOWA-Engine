# Holt alle Logs von PrehistoricLax vom Steam Deck (Spiel-Log, MyGUI-Log, crash.log, Proton-Log) per SSH.
# - Findet das Deck selbst, auch wenn sich seine IP geaendert hat (Name "steamdeck", letzte IP, sonst Suche im Heimnetz).
# - Richtet beim ersten Mal einen SSH-Schluessel ein: einmal Passwort, danach nie wieder.
# Auf dem Deck muss nur einmalig (Desktop-Modus, Konsole) laufen:  sudo systemctl enable --now sshd

$ErrorActionPreference = "Continue"
$user = "deck"
$appId = "5440290"
$scriptFolder = Split-Path -Parent $MyInvocation.MyCommand.Path
$lastIpFile = Join-Path $scriptFolder "deck_ip.txt"
$targetRoot = Join-Path ([Environment]::GetFolderPath("Desktop")) "DeckLogs"
$sshOptions = @("-o", "ConnectTimeout=5", "-o", "StrictHostKeyChecking=accept-new", "-o", "ServerAliveInterval=10")

function Test-Port22([string]$hostName, [int]$timeoutMs)
{
    try
    {
        $client = New-Object System.Net.Sockets.TcpClient
        $task = $client.ConnectAsync($hostName, 22)
        $ok = $task.Wait($timeoutMs) -and $client.Connected
        $client.Close()
        return $ok
    }
    catch
    {
        return $false
    }
}

function Find-SshHostsInLan
{
    $found = @()
    $prefixes = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Where-Object { $_.IPAddress -notlike "127.*" -and $_.IPAddress -notlike "169.254.*" } |
        ForEach-Object { ($_.IPAddress -split "\.")[0..2] -join "." } | Select-Object -Unique
    foreach ($prefix in $prefixes)
    {
        Write-Host "Suche das Deck im Netz $prefix.x ..."
        $attempts = @()
        for ($i = 1; $i -le 254; $i++)
        {
            $client = New-Object System.Net.Sockets.TcpClient
            $attempts += [PSCustomObject]@{ Ip = "$prefix.$i"; Client = $client; Task = $client.ConnectAsync("$prefix.$i", 22) }
        }
        Start-Sleep -Milliseconds 1500
        foreach ($attempt in $attempts)
        {
            if ($attempt.Task.IsCompleted -and -not $attempt.Task.IsFaulted -and $attempt.Client.Connected)
            {
                $found += $attempt.Ip
            }
            $attempt.Client.Close()
        }
    }
    return $found
}

# 1) Deck finden
$candidates = @("steamdeck", "steamdeck.local")
if (Test-Path $lastIpFile)
{
    $candidates = @((Get-Content $lastIpFile -Raw).Trim()) + $candidates
}

$deckHost = $null
foreach ($candidate in $candidates)
{
    if ($candidate -and (Test-Port22 $candidate 2000))
    {
        $deckHost = $candidate
        break
    }
}

if (-not $deckHost)
{
    $hosts = @(Find-SshHostsInLan)
    if ($hosts.Count -eq 1)
    {
        $deckHost = $hosts[0]
    }
    elseif ($hosts.Count -gt 1)
    {
        Write-Host "Mehrere Geraete mit SSH gefunden:"
        for ($i = 0; $i -lt $hosts.Count; $i++) { Write-Host "  [$($i + 1)] $($hosts[$i])" }
        $choice = Read-Host "Welches ist das Deck? Nummer eingeben"
        $deckHost = $hosts[[int]$choice - 1]
    }
}

if (-not $deckHost)
{
    Write-Host ""
    Write-Host "Steam Deck nicht gefunden. Bitte pruefen:"
    Write-Host "  - Deck ist eingeschaltet und NICHT im Ruhemodus, im selben WLAN wie der PC."
    Write-Host "  - SSH laeuft: einmalig im Desktop-Modus in der Konsole: sudo systemctl enable --now sshd"
    exit 1
}

Write-Host "Steam Deck gefunden: $deckHost"
$ip = $deckHost
try { $ip = ([System.Net.Dns]::GetHostAddresses($deckHost) | Where-Object { $_.AddressFamily -eq "InterNetwork" } | Select-Object -First 1).IPAddressToString } catch { }
if ($ip) { Set-Content -Path $lastIpFile -Value $ip -Encoding Ascii } else { $ip = $deckHost }
$target = "$user@$ip"

# 2) SSH-Schluessel: einmal Passwort, danach nie wieder
$keyFile = Join-Path $env:USERPROFILE ".ssh\id_ed25519"
if (-not (Test-Path $keyFile))
{
    New-Item -ItemType Directory -Force -Path (Split-Path $keyFile) | Out-Null
    & ssh-keygen -t ed25519 -N '""' -f $keyFile -q
}

& ssh @sshOptions -o BatchMode=yes $target "true" 2>$null
if ($LASTEXITCODE -ne 0)
{
    Write-Host "Einmalige Einrichtung: Bitte das Passwort vom Deck eingeben (danach nie wieder)."
    Get-Content "$keyFile.pub" | & ssh @sshOptions $target "mkdir -p ~/.ssh && chmod 700 ~/.ssh && tr -d '\r' >> ~/.ssh/authorized_keys && chmod 600 ~/.ssh/authorized_keys"
    if ($LASTEXITCODE -ne 0)
    {
        Write-Host "Anmeldung am Deck fehlgeschlagen."
        exit 1
    }
}

# 3) Logs auf dem Deck einsammeln, als Text (base64) heruebergeben, so geht unterwegs nichts kaputt
$remoteScript = @"
D=`$(mktemp -d)
for base in ~/.local/share/Steam/steamapps /run/media/*/steamapps /run/media/*/*/steamapps /run/media/*/*/*/steamapps; do
  user="`$base/compatdata/$appId/pfx/drive_c/users/steamuser"
  [ -d "`$user" ] || continue
  find -L "`$user" -path '*/NOWA/*' -iname '*.log' 2>/dev/null | while read -r f; do cp --backup=numbered "`$f" "`$D/" 2>/dev/null; echo "`$f" >> "`$D/_gefundene_logs.txt"; done
done
cp ~/steam-$appId.log "`$D/" 2>/dev/null
[ -f "`$D/_gefundene_logs.txt" ] || echo "Keine Spiel-Logs gefunden (Spiel schon einmal gestartet?)" > "`$D/_gefundene_logs.txt"
tar -czf - -C "`$D" . | base64 -w0
rm -rf "`$D"
"@

Write-Host "Hole Logs ..."
$base64 = ($remoteScript | & ssh @sshOptions -o BatchMode=yes $target "tr -d '\r' | bash -s") -join ""
if ($LASTEXITCODE -ne 0 -or -not $base64)
{
    Write-Host "Logs holen fehlgeschlagen."
    exit 1
}

$folder = Join-Path $targetRoot (Get-Date -Format "yyyy-MM-dd_HH-mm-ss")
New-Item -ItemType Directory -Force -Path $folder | Out-Null
$archive = Join-Path $folder "logs.tar.gz"
[System.IO.File]::WriteAllBytes($archive, [Convert]::FromBase64String($base64))
& tar -xzf $archive -C $folder
Remove-Item $archive

Write-Host ""
Get-ChildItem $folder | ForEach-Object { Write-Host ("  " + $_.Name + "  (" + [math]::Round($_.Length / 1KB) + " KB)") }
Write-Host ""
Write-Host "Fertig: $folder"
Start-Process explorer.exe $folder
