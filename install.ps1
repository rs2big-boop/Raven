# Raven Windows installer. Set RAVEN_VERSION=vX.Y.Z to pin a release.
# RAVEN_INSTALL_PREFIX, RAVEN_NO_PATH_UPDATE=1 and RAVEN_NO_EDITOR=1
# support isolated and non-interactive installations (including CI).
$ErrorActionPreference = "Stop"

$Repo = "rs2big-boop/Raven"
$InstallDir = if ($env:RAVEN_INSTALL_PREFIX) { $env:RAVEN_INSTALL_PREFIX } else { Join-Path $HOME ".raven" }
# Resolve against PowerShell's current location (not the process working
# directory), including a relative prefix that does not exist yet.
$InstallProvider = $null
$InstallDrive = $null
$InstallDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($InstallDir, [ref]$InstallProvider, [ref]$InstallDrive)
if ($InstallProvider.Name -ne "FileSystem") { throw "Raven installation prefix must be a FileSystem path." }
$BinDir = Join-Path $InstallDir "bin"
$StdlibDir = Join-Path $InstallDir "stdlib"

$Root = $null
if ($PSScriptRoot) { $Root = $PSScriptRoot }
elseif ($MyInvocation.MyCommand.Path) { $Root = Split-Path -Parent $MyInvocation.MyCommand.Path }
$BinSource = $null
$Version = $null
$TempRoot = $null

try {
    if ($Root) {
        foreach ($candidate in @("bin", "build\Release", "build")) {
            $dir = Join-Path $Root $candidate
            if (Test-Path (Join-Path $dir "raven.exe") -PathType Leaf) {
                $BinSource = $dir
                break
            }
        }
    }
    if (-not $BinSource) {
        $Version = $env:RAVEN_VERSION
        if (-not $Version) {
            $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest"
            $Version = $release.tag_name
        }
        $Version = $Version -replace '^v', ''
        if ($Version -notmatch '^\d+\.\d+\.\d+$') {
            throw "Could not determine a stable Raven release version."
        }
        $Name = "raven-v$Version-windows-x86_64"
        $Url = "https://github.com/$Repo/releases/download/v$Version/$Name.zip"
        $TempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("raven-" + [Guid]::NewGuid().ToString("N"))
        New-Item -ItemType Directory -Path $TempRoot | Out-Null
        $Zip = Join-Path $TempRoot "$Name.zip"
        $HashFile = "$Zip.sha256"
        Invoke-WebRequest -Uri $Url -OutFile $Zip -UseBasicParsing
        Invoke-WebRequest -Uri "$Url.sha256" -OutFile $HashFile -UseBasicParsing
        $ExpectedHash = ((Get-Content -LiteralPath $HashFile -TotalCount 1) -split '\s+')[0]
        $ActualHash = (Get-FileHash -LiteralPath $Zip -Algorithm SHA256).Hash
        if ($ExpectedHash -notmatch '^[0-9a-fA-F]{64}$' -or $ExpectedHash -ne $ActualHash) {
            throw "Raven archive SHA-256 verification failed."
        }
        Expand-Archive -LiteralPath $Zip -DestinationPath $TempRoot
        $Root = Join-Path $TempRoot $Name
        $BinSource = Join-Path $Root "bin"
    }

    foreach ($tool in @("raven.exe", "ravenc.exe", "rvm.exe")) {
        if (-not (Test-Path (Join-Path $BinSource $tool) -PathType Leaf)) { throw "Missing executable: $tool" }
    }
    $LocalStdlib = Join-Path $Root "stdlib"
    if (-not (Test-Path (Join-Path $LocalStdlib "math.rvn") -PathType Leaf)) { throw "Missing Raven standard library." }
    $Banner = & (Join-Path $BinSource "raven.exe") --version
    $VersionMatch = [regex]::Match([string]$Banner, '^Raven\s+(\d+\.\d+\.\d+)(\s|$)')
    if ($LASTEXITCODE -ne 0 -or -not $VersionMatch.Success) { throw "Cannot execute Raven package." }
    if ($Version -and $VersionMatch.Groups[1].Value -ne $Version) { throw "Release v$Version contains a binary reporting v$($VersionMatch.Groups[1].Value); refusing a mislabelled installation." }

    New-Item -ItemType Directory -Path $BinDir, $StdlibDir -Force | Out-Null
    foreach ($tool in @("raven.exe", "ravenc.exe", "rvm.exe", "rvndb.exe")) {
        $file = Join-Path $BinSource $tool
        if (Test-Path $file -PathType Leaf) { Copy-Item -LiteralPath $file -Destination $BinDir -Force }
    }
    # Older/local builds may use app-local runtime DLLs. Copy those too.
    Get-ChildItem -LiteralPath $BinSource -Filter "*.dll" -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $BinDir -Force
    }
    Copy-Item (Join-Path $LocalStdlib "*") -Destination $StdlibDir -Recurse -Force
    $Licenses = Join-Path $Root "licenses"
    if (Test-Path $Licenses -PathType Container) {
        $DestLicenses = Join-Path $InstallDir "licenses"
        New-Item -ItemType Directory -Path $DestLicenses -Force | Out-Null
        Copy-Item (Join-Path $Licenses "*") -Destination $DestLicenses -Recurse -Force
    }

    $Banner = & (Join-Path $BinDir "raven.exe") --version
    if ($LASTEXITCODE -ne 0 -or $Banner -notmatch '^Raven\s+\d+\.\d+\.\d+(\s|$)') { throw "Installed Raven failed to start." }
    Write-Host $Banner

    if ($env:RAVEN_NO_PATH_UPDATE -ne "1") {
        $UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
        $Entries = @($UserPath -split ';' | Where-Object { $_ })
        if ($Entries -notcontains $BinDir) {
            $NewPath = (@($BinDir) + $Entries) -join ';'
            [Environment]::SetEnvironmentVariable("Path", $NewPath, "User")
        }
        if (($env:Path -split ';') -notcontains $BinDir) { $env:Path = "$BinDir;$env:Path" }
    }

    $EditorScript = Join-Path $Root "scripts\install_vscode_ext.ps1"
    if ($env:RAVEN_NO_EDITOR -ne "1" -and (Test-Path $EditorScript -PathType Leaf)) {
        try {
            # The editor helper may call exit; launch it in a separate process.
            $PowerShell = (Get-Process -Id $PID).Path
            & $PowerShell -NoProfile -ExecutionPolicy Bypass -File $EditorScript
            if ($LASTEXITCODE -ne 0) { Write-Warning "Editor integration skipped." }
        } catch { Write-Warning "Editor integration skipped: $_" }
    }
    Write-Host "Raven installed to $BinDir. Standard library: $StdlibDir" -ForegroundColor Green
} finally {
    if ($TempRoot -and (Test-Path $TempRoot)) { Remove-Item -LiteralPath $TempRoot -Recurse -Force }
}
