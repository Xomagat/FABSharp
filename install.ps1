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

function Get-FabSourceRoot([string]$ExtractDir, [string]$ExeName) {
    $exe = Get-ChildItem -Path $ExtractDir -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -ieq $ExeName } |
        Sort-Object { $_.FullName.Length } |
        Select-Object -First 1
    if (-not $exe) {
        throw "Could not find $ExeName inside the archive. The archive layout is unexpected."
    }

    # Prefer the shallowest directory that looks like a FAB# install root
    # (contains the binary and lib/ or tools/).
    $dir = $exe.Directory
    while ($null -ne $dir) {
        $hasExe = Test-Path (Join-Path $dir.FullName $ExeName)
        $hasLib = Test-Path (Join-Path $dir.FullName 'lib')
        $hasTools = Test-Path (Join-Path $dir.FullName 'tools')
        if ($hasExe -and ($hasLib -or $hasTools)) { return $dir.FullName }
        if ($dir.FullName -eq $ExtractDir) { break }
        $parent = $dir.Parent
        if ($null -eq $parent) { break }
        $dir = $parent
    }

    # Fallback: use the directory containing the binary.
    return $exe.Directory.FullName
}

function Copy-MissingInstallDir([string]$ExtractDir, [string]$InstallDir, [string]$Name) {
    $dst = Join-Path $InstallDir $Name
    if (Test-Path $dst) { return }

    $src = Get-ChildItem -Path $ExtractDir -Recurse -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -ieq $Name } |
        Sort-Object { $_.FullName.Length } |
        Select-Object -First 1
    if ($null -ne $src) {
        Write-Host "[fab] Copying missing '$Name' from: $($src.FullName)"
        New-Item -ItemType Directory -Force -Path $dst | Out-Null
        Copy-Item -Path (Join-Path $src.FullName '*') -Destination $dst -Recurse -Force
    }
}

# Ensure TLS 1.2 for GitHub downloads on Windows PowerShell 5.1
try {
    $protocols = [Net.ServicePointManager]::SecurityProtocol
    if (($protocols -band [Net.SecurityProtocolType]::Tls12) -eq 0) {
        [Net.ServicePointManager]::SecurityProtocol = $protocols -bor [Net.SecurityProtocolType]::Tls12
    }
} catch {
    # Ignore on platforms where this enum is unavailable.
}

$url = "https://github.com/$Repo/releases/latest/download/$Asset"
$tmpRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("fab-install-" + [guid]::NewGuid().ToString('N'))
$zipPath = Join-Path $tmpRoot $Asset
$extractDir = Join-Path $tmpRoot 'extract'

try {
    New-Item -ItemType Directory -Force -Path $tmpRoot | Out-Null
    New-Item -ItemType Directory -Force -Path $extractDir | Out-Null

    Write-Host "[fab] Downloading $url"
    $prevProgress = $ProgressPreference
    try {
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -Uri $url -OutFile $zipPath -UseBasicParsing
    } catch {
        throw "Failed to download $url. Make sure the latest release contains '$Asset'. $($_.Exception.Message)"
    } finally {
        $ProgressPreference = $prevProgress
    }

    if (-not (Test-Path -LiteralPath $zipPath)) {
        throw "Download failed: file not found at $zipPath"
    }
    $zipSize = (Get-Item -LiteralPath $zipPath).Length
    if ($zipSize -lt 1024) {
        throw "Downloaded file is too small ($zipSize bytes). The release asset '$Asset' may be missing or the download URL is wrong: $url"
    }

    Write-Host "[fab] Extracting archive"
    try {
        Expand-Archive -LiteralPath $zipPath -DestinationPath $extractDir -Force
    } catch {
        throw "Failed to extract '$zipPath'. The downloaded file may not be a valid zip archive. $($_.Exception.Message)"
    }

    $srcRoot = Get-FabSourceRoot -ExtractDir $extractDir -ExeName 'fab.exe'
    Write-Host "[fab] Found install files in: $srcRoot"

    $parent = Split-Path -Parent $InstallDir
    if (-not [string]::IsNullOrEmpty($parent) -and -not (Test-Path $parent)) {
        New-Item -ItemType Directory -Force -Path $parent | Out-Null
    }

    if (Test-Path $InstallDir) {
        Write-Host "[fab] Removing existing installation: $InstallDir"
        Remove-Item -LiteralPath $InstallDir -Recurse -Force
    }

    Write-Host "[fab] Installing to $InstallDir"
    New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
    Copy-Item -Path (Join-Path $srcRoot '*') -Destination $InstallDir -Recurse -Force

    # Some archives may place lib/tools in a different location than fab.exe; recover them.
    Copy-MissingInstallDir -ExtractDir $extractDir -InstallDir $InstallDir -Name 'lib'
    Copy-MissingInstallDir -ExtractDir $extractDir -InstallDir $InstallDir -Name 'tools'

    $installedExe = Join-Path $InstallDir 'fab.exe'
    if (-not (Test-Path $installedExe)) {
        throw "Installation finished copying files, but fab.exe was not found in $InstallDir."
    }

    Add-UserPathEntry -Entry $InstallDir
    $toolsDir = Join-Path $InstallDir 'tools'
    if (Test-Path $toolsDir) {
        Add-UserPathEntry -Entry $toolsDir
    } else {
        Write-Host "[fab] Warning: tools folder was not found at $toolsDir. The compiler may not be able to link programs."
    }

    $libDir = Join-Path $InstallDir 'lib'
    if (-not (Test-Path $libDir)) {
        Write-Host "[fab] Warning: lib folder was not found at $libDir. The compiler may not find the standard library."
    }

    Write-Host ""
    Write-Host "[fab] FAB# installed successfully to $InstallDir"
    Write-Host "[fab] Open a new terminal, then run: fab --version"
}
finally {
    if (Test-Path $tmpRoot) {
        Remove-Item -LiteralPath $tmpRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}
