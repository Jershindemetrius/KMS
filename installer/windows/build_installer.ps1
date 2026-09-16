# Karunya Monitoring System (KMS) - Windows Setup Packaging Script
# Automated Native C++20 Release Build & Setup Generation

param(
    [string]$BuildType = "Release",
    [string]$OutputDir = "$PSScriptRoot\..\..\out\installer"
)

$ErrorActionPreference = "Stop"

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "  Karunya Monitoring System (KMS) - Windows Setup Builder  " -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan

$WorkspaceRoot = (Resolve-Path "$PSScriptRoot\..\..").Path
$BuildDir = "$WorkspaceRoot\out\build\x64-$($BuildType.ToLower())"

if (-not (Test-Path $OutputDir)) {
    New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
}

Write-Host "[1/3] Configuring CMake for $BuildType..." -ForegroundColor Yellow
& cmake -B "$BuildDir" -G Ninja "-DCMAKE_BUILD_TYPE=$BuildType"
if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed!"
}

Write-Host "[2/3] Building All Components (kms-server, kms-agent, kms-certgen, kms-uninstall, kms-setup)..." -ForegroundColor Yellow
& ninja -C "$BuildDir" kms-server kms-agent kms-certgen kms-uninstall kms-setup
if ($LASTEXITCODE -ne 0) {
    Write-Error "Ninja build failed!"
}

$SetupExe = "$BuildDir\apps\kms-tools\kms-setup.exe"
$FinalInstaller = "$OutputDir\KMS-Setup-1.0.0-Windows.exe"

if (-not (Test-Path $SetupExe)) {
    Write-Error "Setup executable not found at: $SetupExe"
}

Write-Host "[3/3] Packaging Final Setup File..." -ForegroundColor Yellow
Copy-Item "$SetupExe" -Destination "$FinalInstaller" -Force

$fileInfo = Get-Item "$FinalInstaller"
Write-Host ""
Write-Host "============================================================" -ForegroundColor Green
Write-Host "  SUCCESS! Windows Setup Package Generated:               " -ForegroundColor Green
Write-Host "  Path: $($fileInfo.FullName)" -ForegroundColor White
Write-Host "  Size: $([math]::Round($fileInfo.Length / 1MB, 2)) MB ($($fileInfo.Length) bytes)" -ForegroundColor White
Write-Host "============================================================" -ForegroundColor Green
