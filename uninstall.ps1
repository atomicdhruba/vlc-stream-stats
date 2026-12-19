$ErrorActionPreference = "Stop"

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
    throw "Could not locate VLC installation."
}

$dstDll     = Join-Path $vlcDir "plugins\spu\libstream_stats_plugin.dll"
$cacheGen   = Join-Path $vlcDir "vlc-cache-gen.exe"
$pluginsDir = Join-Path $vlcDir "plugins"
$vlcrc      = Join-Path $env:APPDATA "vlc\vlcrc"
$utf8NoBom  = New-Object System.Text.UTF8Encoding($false)

$running = Get-Process -Name "vlc" -ErrorAction SilentlyContinue
if ($running) {
    Write-Host "VLC is currently running. Please close VLC first, then re-run uninstall.bat." -ForegroundColor Yellow
    exit 1
}

if (Test-Path $dstDll) {
    Remove-Item -Path $dstDll -Force
    Write-Host "[OK] Removed $dstDll" -ForegroundColor Green
} else {
    Write-Host "[INFO] Plugin DLL already absent: $dstDll"
}

if (Test-Path $cacheGen) {
    & $cacheGen $pluginsDir
    Write-Host "[OK] Rebuilt VLC plugin cache" -ForegroundColor Green
}

if (Test-Path $vlcrc) {
    $lines = [System.Collections.Generic.List[string]]([System.IO.File]::ReadAllLines($vlcrc, [System.Text.Encoding]::UTF8))
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^sub-source=(.*)$') {
            $cur = $Matches[1].Trim()
            $parts = @($cur.Split(':') | Where-Object { $_ -ne "" -and $_ -ne "stream_stats" })
            if ($parts.Count -gt 0) {
                $lines[$i] = "sub-source=" + ($parts -join ':')
            } else {
                $lines[$i] = "#sub-source="
            }
        }
        elseif ($lines[$i] -match '^key-play-bookmark3=$') {
            $lines[$i] = "#key-play-bookmark3=F3"
        }
        elseif ($lines[$i] -match '^key-set-bookmark3=$') {
            $lines[$i] = "#key-set-bookmark3=Ctrl+F3"
        }
    }
    [System.IO.File]::WriteAllLines($vlcrc, $lines, $utf8NoBom)
    Write-Host "[OK] Disabled stream_stats and restored F3 bookmark default in $vlcrc" -ForegroundColor Green
}

Write-Host "Uninstall complete." -ForegroundColor Cyan
