$ErrorActionPreference = "Stop"

# Auto-detect 64-bit VLC install directory (Registry -> default Program Files path)
$vlcDir = $null
foreach ($regPath in @("HKLM:\SOFTWARE\VideoLAN\VLC", "HKLM:\SOFTWARE\WOW6432Node\VideoLAN\VLC")) {
    if (Test-Path $regPath) {
        $prop = (Get-ItemProperty -Path $regPath -Name "InstallDir" -ErrorAction SilentlyContinue).InstallDir
        if ($prop -and (Test-Path (Join-Path $prop "vlc.exe"))) {
            $vlcDir = $prop.TrimEnd('\')
            break
        }
    }
}
if (-not $vlcDir -and (Test-Path "C:\Program Files\VideoLAN\VLC\vlc.exe")) {
    $vlcDir = "C:\Program Files\VideoLAN\VLC"
}
if (-not $vlcDir) {
    throw "Could not locate VLC installation. Please install 64-bit VLC 3.0.x first."
}

$vlcExe = Join-Path $vlcDir "vlc.exe"
$peBytes = [System.IO.File]::ReadAllBytes($vlcExe)
$peOffset = [BitConverter]::ToInt32($peBytes, 0x3C)
$machine = [BitConverter]::ToUInt16($peBytes, $peOffset + 4)
if ($machine -ne 0x8664) {
    throw "Detected VLC at $vlcDir is not 64-bit (PE machine: 0x$($machine.ToString('X4'))). This plugin requires 64-bit VLC 3.0.x."
}

$spuDir     = Join-Path $vlcDir "plugins\spu"
$srcDll     = Join-Path $PSScriptRoot "libstream_stats_plugin.dll"
$dstDll     = Join-Path $spuDir "libstream_stats_plugin.dll"
$cacheGen   = Join-Path $vlcDir "vlc-cache-gen.exe"
$pluginsDir = Join-Path $vlcDir "plugins"
$vlcrc      = Join-Path $env:APPDATA "vlc\vlcrc"
$utf8NoBom  = New-Object System.Text.UTF8Encoding($false)

if (-not (Test-Path $srcDll)) {
    throw "Plugin binary not found next to installer: $srcDll"
}
if (-not (Test-Path $spuDir)) {
    throw "VLC plugins folder not found: $spuDir"
}

$running = Get-Process -Name "vlc" -ErrorAction SilentlyContinue
if ($running) {
    Write-Host "VLC is currently running (PID(s): $($running.Id -join ', '))." -ForegroundColor Yellow
    Write-Host "Please close VLC first, then re-run install.bat." -ForegroundColor Yellow
    exit 1
}

Copy-Item -Path $srcDll -Destination $dstDll -Force
Write-Host "[OK] Installed $dstDll" -ForegroundColor Green

if (Test-Path $cacheGen) {
    & $cacheGen $pluginsDir
    Write-Host "[OK] Rebuilt VLC plugin cache" -ForegroundColor Green
}

function Set-VlcrcOption([System.Collections.Generic.List[string]]$lines, [string]$key, [string]$value, [string]$section) {
    $escaped = [regex]::Escape($key)
    $foundComment = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match "^$escaped=") {
            $lines[$i] = "$key=$value"
            return
        }
        if ($lines[$i] -match "^#$escaped=" -and $foundComment -lt 0) {
            $foundComment = $i
        }
    }
    if ($foundComment -ge 0) {
        $lines[$foundComment] = "$key=$value"
    } else {
        $lines.Add("")
        $lines.Add("[$section]")
        $lines.Add("$key=$value")
    }
}

$vlcCfgDir = Split-Path -Parent $vlcrc
if (-not (Test-Path $vlcCfgDir)) {
    New-Item -ItemType Directory -Force -Path $vlcCfgDir | Out-Null
}

if (Test-Path $vlcrc) {
    $bak = "$vlcrc.stream_stats.bak"
    if (-not (Test-Path $bak)) {
        Copy-Item -Path $vlcrc -Destination $bak -Force
        Write-Host "[OK] Backed up config to $bak" -ForegroundColor Green
    }
    $lines = [System.Collections.Generic.List[string]]([System.IO.File]::ReadAllLines($vlcrc, [System.Text.Encoding]::UTF8))

    $subVal = "stream_stats"
    foreach ($ln in $lines) {
        if ($ln -match '^sub-source=(.*)$') {
            $cur = $Matches[1].Trim()
            $parts = @()
            if ($cur -ne "") {
                $parts = @($cur.Split(':') | Where-Object { $_ -ne "" })
            }
            if ($parts -notcontains "stream_stats") {
                $parts += "stream_stats"
            }
            $subVal = ($parts -join ':')
            break
        }
    }
    Set-VlcrcOption $lines "sub-source" $subVal "core"
    Set-VlcrcOption $lines "key-play-bookmark3" "" "core"
    Set-VlcrcOption $lines "key-set-bookmark3" "" "core"
    Set-VlcrcOption $lines "stream-stats-key" "F3" "stream_stats"
    Set-VlcrcOption $lines "stream-stats-alt-key" "Ctrl+Alt+d" "stream_stats"
    Set-VlcrcOption $lines "stream-stats-pos-key" "Ctrl+F3" "stream_stats"
    Set-VlcrcOption $lines "stream-stats-mode-key" "Shift+F3" "stream_stats"

    [System.IO.File]::WriteAllLines($vlcrc, $lines, $utf8NoBom)
} else {
    $init = @(
        "[core]",
        "sub-source=stream_stats",
        "key-play-bookmark3=",
        "key-set-bookmark3=",
        "",
        "[stream_stats]",
        "stream-stats-key=F3",
        "stream-stats-alt-key=Ctrl+Alt+d",
        "stream-stats-pos-key=Ctrl+F3",
        "stream-stats-mode-key=Shift+F3"
    )
    [System.IO.File]::WriteAllLines($vlcrc, $init, $utf8NoBom)
}

Write-Host "[OK] Enabled stream_stats and bound F3 / Ctrl+F3 / Shift+F3 in $vlcrc" -ForegroundColor Green
Write-Host ""
Write-Host "Installation complete!" -ForegroundColor Cyan
Write-Host "Open VLC normally and play any stream/video:"
Write-Host "  F3        -> Toggle overlay ON / OFF  (backup: Ctrl+Alt+D)"
Write-Host "  Ctrl+F3   -> Cycle corner (TL / TR / BR / BL)"
Write-Host "  Shift+F3  -> Toggle Full / Compact mode"
Write-Host ""
Write-Host "Tip: Customize shortcuts, colors, opacity, and font size in:"
Write-Host "  VLC -> Tools -> Preferences -> All -> Video -> Subtitles / OSD -> Stream Stats"
