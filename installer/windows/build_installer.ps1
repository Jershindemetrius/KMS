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

# Auto-detect and initialize Visual Studio tools (CMake, Ninja, MSVC) if not in PATH
if (-not (Get-Command cmake -ErrorAction SilentlyContinue) -or -not (Get-Command ninja -ErrorAction SilentlyContinue) -or -not (Get-Command cl -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vsPath = ""
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
    if (-not $vsPath) {
        $candidates = @(
            "C:\Program Files\Microsoft Visual Studio\18\Community",
            "C:\Program Files\Microsoft Visual Studio\2022\Community",
            "C:\Program Files\Microsoft Visual Studio\2022\Professional",
            "C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
        )
        foreach ($c in $candidates) {
            if (Test-Path $c) { $vsPath = $c; break }
        }
    }
    if ($vsPath) {
        $devCmd = "$vsPath\Common7\Tools\VsDevCmd.bat"
        $vcvars = "$vsPath\VC\Auxiliary\Build\vcvars64.bat"
        $targetBatch = if (Test-Path $devCmd) { $devCmd } else { $vcvars }
        
        if (Test-Path $targetBatch) {
            $output = cmd.exe /c "`"$targetBatch`" -arch=x64 >nul 2>&1 && set"
            foreach ($line in $output) {
                $idx = $line.IndexOf('=')
                if ($idx -gt 0) {
                    $key = $line.Substring(0, $idx)
                    $val = $line.Substring($idx + 1)
                    [System.Environment]::SetEnvironmentVariable($key, $val, "Process")
                }
            }
        }

        # Add CMake and Ninja paths if not yet in PATH
        $cmakeBin = "$vsPath\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
        $ninjaBin = "$vsPath\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
        if (Test-Path $cmakeBin) {
            $env:PATH = "$cmakeBin;$ninjaBin;$env:PATH"
        }
    }
}

if (-not (Test-Path $OutputDir)) {
    New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
}

Write-Host "[1/3] Configuring CMake for $BuildType..." -ForegroundColor Yellow
& cmake -B "$BuildDir" -G Ninja "-DCMAKE_BUILD_TYPE=$BuildType"
if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed!"
}

Write-Host "[2/3] Building All Components (kms-server, kms-console, kms-agent, kms-certgen, kms-uninstall, kms-setup)..." -ForegroundColor Yellow
& ninja -C "$BuildDir" kms-server kms-console kms-agent kms-certgen kms-uninstall kms-setup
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
