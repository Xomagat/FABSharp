param(
    [string]$InstallDir = (Join-Path $env:USERPROFILE 'fab'),
    [string]$Repo = 'Xomagat/FABSharp',
    [string]$Asset = 'windows.zip'
)

$ErrorActionPreference = 'Stop'

function Add-UserPathEntry([string]$Entry) {
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    if ([string]::IsNullOrEmpty($userPath)) { $parts = @() }
    else { $parts = $userPath -split ';' | Where-Object { $_ -ne '' } }

    $already = $false
    foreach ($p in $parts) {
        if ($p.TrimEnd('\').ToLowerInvariant() -eq $Entry.TrimEnd('\').ToLowerInvariant()) { $already = $true; break }
    }

    if (-not $already) {
        $newPath = if ($parts.Count -eq 0) { $Entry } else { ($parts + $Entry) -join ';' }
        [Environment]::SetEnvironmentVariable('Path', $newPath, 'User')
        Write-Host "[fab] Added to user PATH: $Entry"
    } else {
        Write-Host "[fab] Already in user PATH: $Entry"
    }

    $sessionParts = $env:Path -split ';' | Where-Object { $_ -ne '' }
    $inSession = $false
    foreach ($p in $sessionParts) {
        if ($p.TrimEnd('\').ToLowerInvariant() -eq $Entry.TrimEnd('\').ToLowerInvariant()) { $inSession = $true; break }
    }
    if (-not $inSession) { $env:Path = "$env:Path;$Entry" }
}

$url = "https://github.com/$Repo/releases/latest/download/$Asset"
$tmpRoot = Join-Path $env:TEMP ("fab-install-" + [guid]::NewGuid().ToString('N'))
$zipPath = Join-Path $tmpRoot $Asset
$extractDir = Join-Path $tmpRoot 'extract'

try {
    New-Item -ItemType Directory -Force -Path $tmpRoot | Out-Null
    New-Item -ItemType Directory -Force -Path $extractDir | Out-Null

    Write-Host "[fab] Downloading $url"
    try {
        Invoke-WebRequest -Uri $url -OutFile $zipPath -UseBasicParsing
    } catch {
        throw "Failed to download $url. Make sure the latest release contains '$Asset'. $_"
    }

    Write-Host "[fab] Extracting archive"
    Expand-Archive -Path $zipPath -DestinationPath $extractDir -Force

    $fabExe = Get-ChildItem -Path $extractDir -Recurse -File -Filter 'fab.exe' |
        Where-Object { $_.Name -ieq 'fab.exe' } |
        Select-Object -First 1
    if (-not $fabExe) {
        throw "Could not find fab.exe inside the archive. The archive layout is unexpected."
    }

    $srcDir = $fabExe.Directory.FullName
    $srcRoot = $srcDir
    # If archive contains a single top-level folder with fab.exe inside it, use that folder.
    $topItems = @(Get-ChildItem -Path $extractDir -Force)
    if ($topItems.Count -eq 1 -and $topItems[0].PSIsContainer) {
        $candidateExe = Join-Path $topItems[0].FullName 'fab.exe'
        if (Test-Path $candidateExe) { $srcRoot = $topItems[0].FullName }
    }

    if (Test-Path $InstallDir) {
        Write-Host "[fab] Removing existing installation: $InstallDir"
        Remove-Item -Recurse -Force -Path $InstallDir
    }

    Write-Host "[fab] Installing to $InstallDir"
    New-Item -ItemType Directory -Force -Path (Split-Path $InstallDir -Parent) | Out-Null
    Copy-Item -Recurse -Force -Path $srcRoot -Destination $InstallDir

    $installedExe = Join-Path $InstallDir 'fab.exe'
    if (-not (Test-Path $installedExe)) {
        # fallback: copy the detected directory contents
        if (Test-Path $InstallDir) { Remove-Item -Recurse -Force -Path $InstallDir }
        New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
        Copy-Item -Recurse -Force -Path (Join-Path $srcDir '*') -Destination $InstallDir
    }

    if (-not (Test-Path (Join-Path $InstallDir 'fab.exe'))) {
        throw "Installation finished copying files, but fab.exe was not found in $InstallDir."
    }

    Add-UserPathEntry -Entry $InstallDir
    $toolsDir = Join-Path $InstallDir 'tools'
    if (Test-Path $toolsDir) {
        Add-UserPathEntry -Entry $toolsDir
    } else {
        Write-Host "[fab] Warning: tools folder was not found at $toolsDir"
    }

    Write-Host ""
    Write-Host "[fab] FAB# installed successfully."
    Write-Host "[fab] Open a new terminal, then run: fab --version"
}
finally {
    if (Test-Path $tmpRoot) {
        Remove-Item -Recurse -Force -Path $tmpRoot -ErrorAction SilentlyContinue
    }
}
