<#
.SYNOPSIS
    Installs VMP CLI (vmp-cli) on Windows directly from the terminal.
.EXAMPLE
    irm https://raw.githubusercontent.com/hamzabellouch/vmp/main/scripts/install_cli.ps1 | iex
#>
$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$Repo = "hamzabellouch/vmp"
$InstallDir = Join-Path $env:LOCALAPPDATA "VMP\bin"
$TargetExe = Join-Path $InstallDir "vmp-cli.exe"
$AliasCmd = Join-Path $InstallDir "vmp_cli.cmd"

Write-Host "=== Installing VMP CLI for Windows ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null

# Optional local build check when executed from inside a cloned repository
$LocalExe = $null
if ($PSScriptRoot) {
    $Candidate = Join-Path (Split-Path -Parent $PSScriptRoot) "build\cli\vmp-cli.exe"
    if (Test-Path $Candidate) {
        $LocalExe = $Candidate
    }
}

if ($LocalExe) {
    Write-Host "Using local build: $LocalExe"
    Copy-Item -Path $LocalExe -Destination $TargetExe -Force
} else {
    $ApiUrl = "https://api.github.com/repos/$Repo/releases/latest"
    Write-Host "Fetching latest release metadata from GitHub..."
    $Release = Invoke-RestMethod -Uri $ApiUrl -Headers @{ "User-Agent" = "VMP-CLI-Installer" }

    $Asset = $Release.assets | Where-Object { $_.name -match '^VMP-.*-Windows-x64\.zip$' } | Select-Object -First 1
    if (-not $Asset) {
        throw "Could not find Windows release asset (VMP-*-Windows-x64.zip) in release $($Release.tag_name)."
    }

    $TempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("vmp-cli-install-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force -Path $TempDir | Out-Null
    $ZipPath = Join-Path $TempDir $Asset.name

    try {
        Write-Host "Downloading $($Asset.name) ($($Release.tag_name))..."
        Invoke-WebRequest -Uri $Asset.browser_download_url -OutFile $ZipPath -Headers @{ "User-Agent" = "VMP-CLI-Installer" }

        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $Archive = [System.IO.Compression.ZipFile]::OpenRead($ZipPath)
        try {
            $CliEntry = $Archive.Entries | Where-Object { $_.Name -ieq "vmp-cli.exe" } | Select-Object -First 1
            if (-not $CliEntry) {
                throw "vmp-cli.exe was not found inside $($Asset.name)."
            }
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($CliEntry, $TargetExe, $true)
        } finally {
            $Archive.Dispose()
        }
    } finally {
        Remove-Item -Recurse -Force $TempDir -ErrorAction SilentlyContinue
    }
}

# Provide vmp_cli alias alongside vmp-cli
"@`"%~dp0vmp-cli.exe`" %*" | Set-Content -Path $AliasCmd -Encoding ASCII

# Add install directory to User PATH if missing
$UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
$PathEntries = @()
if ($UserPath) {
    $PathEntries = $UserPath -split ';' | Where-Object { $_ -ne '' }
}
$AlreadyInUserPath = $PathEntries | Where-Object { $_.TrimEnd('\') -ieq $InstallDir.TrimEnd('\') }
if (-not $AlreadyInUserPath) {
    $NewUserPath = (@($PathEntries) + $InstallDir) -join ';'
    [Environment]::SetEnvironmentVariable("Path", $NewUserPath, "User")
    Write-Host "Added $InstallDir to your User PATH." -ForegroundColor Green
}

# Also expose in the current terminal session immediately
if (-not (($env:Path -split ';') | Where-Object { $_.TrimEnd('\') -ieq $InstallDir.TrimEnd('\') })) {
    $env:Path = "$InstallDir;$env:Path"
}

Write-Host ""
& $TargetExe --version
Write-Host "Installed successfully to: $TargetExe" -ForegroundColor Green
Write-Host "Run 'vmp-cli --help' or 'vmp_cli --help' (restart terminal if opened before installation)."
