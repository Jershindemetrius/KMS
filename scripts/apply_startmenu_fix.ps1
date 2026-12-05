$userSm = [Environment]::GetFolderPath('Programs') + '\Karunya Monitoring System'
New-Item -ItemType Directory -Force -Path $userSm | Out-Null
$wsh = New-Object -ComObject WScript.Shell

# 1. Main app shortcut in user Start Menu folder
$sc = $wsh.CreateShortcut($userSm + '\Karunya Monitoring System.lnk')
$sc.TargetPath = 'C:\Program Files\KMS\bin\kms-console.exe'
$sc.WorkingDirectory = 'C:\Program Files\KMS\bin'
$sc.Description = 'Karunya Monitoring System'
$sc.IconLocation = 'C:\Program Files\KMS\bin\kms-console.exe,0'
$sc.Save()

# 2. Main app shortcut in user Start Menu Programs root
$scRoot = $wsh.CreateShortcut([Environment]::GetFolderPath('Programs') + '\Karunya Monitoring System.lnk')
$scRoot.TargetPath = 'C:\Program Files\KMS\bin\kms-console.exe'
$scRoot.WorkingDirectory = 'C:\Program Files\KMS\bin'
$scRoot.Description = 'Karunya Monitoring System'
$scRoot.IconLocation = 'C:\Program Files\KMS\bin\kms-console.exe,0'
$scRoot.Save()

# 3. Dedicated Uninstall shortcut in user Start Menu
$scUn = $wsh.CreateShortcut($userSm + '\Uninstall Karunya Monitoring System.lnk')
$scUn.TargetPath = 'C:\Program Files\KMS\uninstall.exe'
$scUn.WorkingDirectory = 'C:\Program Files\KMS'
$scUn.Description = 'Uninstall Karunya Monitoring System'
$scUn.IconLocation = 'C:\Program Files\KMS\uninstall.exe,0'
$scUn.Save()

# 4. Also register in HKCU so user-level search binds to it
$hkcuPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\KarunyaMonitoringSystem'
if (-not (Test-Path $hkcuPath)) {
    New-Item -Path $hkcuPath -Force | Out-Null
}
Set-ItemProperty -Path $hkcuPath -Name 'DisplayName' -Value 'Karunya Monitoring System' -Force
Set-ItemProperty -Path $hkcuPath -Name 'DisplayVersion' -Value '1.0.0' -Force
Set-ItemProperty -Path $hkcuPath -Name 'Publisher' -Value 'Karunya Institute of Technology and Sciences' -Force
Set-ItemProperty -Path $hkcuPath -Name 'UninstallString' -Value '"C:\Program Files\KMS\uninstall.exe"' -Force
Set-ItemProperty -Path $hkcuPath -Name 'QuietUninstallString' -Value '"C:\Program Files\KMS\uninstall.exe" /S' -Force
Set-ItemProperty -Path $hkcuPath -Name 'InstallLocation' -Value 'C:\Program Files\KMS' -Force
Set-ItemProperty -Path $hkcuPath -Name 'DisplayIcon' -Value 'C:\Program Files\KMS\bin\kms-console.exe,0' -Force
Set-ItemProperty -Path $hkcuPath -Name 'NoModify' -Value 1 -Type DWord -Force
Set-ItemProperty -Path $hkcuPath -Name 'NoRepair' -Value 1 -Type DWord -Force
Set-ItemProperty -Path $hkcuPath -Name 'WindowsInstaller' -Value 0 -Type DWord -Force

Write-Host 'USER_STARTMENU_AND_REGISTRY_SUCCESS'
