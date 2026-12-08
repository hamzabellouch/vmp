<#
.SYNOPSIS
    Installs VMP CLI (vmp-cli) on Windows directly from the terminal.
.EXAMPLE
    irm https://raw.githubusercontent.com/hamzabellouch/vmp/main/scripts/install_cli.ps1 | iex
#>
$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$Repo = "hamzabellouch/vmp"
$CliUrl = "https://raw.githubusercontent.com/$Repo/cli-bin/windows-x64/vmp-cli.exe"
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
    Write-Host "Downloading vmp-cli.exe from $Repo (cli-bin)..."
    $TempExe = Join-Path ([System.IO.Path]::GetTempPath()) ("vmp-cli-" + [Guid]::NewGuid().ToString("N") + ".exe")
    try {
        Invoke-WebRequest -Uri $CliUrl -OutFile $TempExe -Headers @{ "User-Agent" = "VMP-CLI-Installer" }
        Move-Item -Path $TempExe -Destination $TargetExe -Force
    } finally {
        Remove-Item -Force $TempExe -ErrorAction SilentlyContinue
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
