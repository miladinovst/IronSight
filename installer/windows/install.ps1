<#
.SYNOPSIS
    Installs IronSight per-user into %LOCALAPPDATA%\IronSight (no administrator privileges required).
#>
$ErrorActionPreference = "Stop"

$InstallDir = Join-Path $env:LOCALAPPDATA "IronSight"
$ScriptDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot   = Resolve-Path (Join-Path $ScriptDir "..\..") -ErrorAction SilentlyContinue

function Find-SourceFile([string]$Name) {
    $candidates = @(
        (Join-Path $ScriptDir $Name),
        (Join-Path $RepoRoot "build\$Name"),
        (Join-Path $RepoRoot "assets\$Name"),
        (Join-Path $RepoRoot $Name)
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    return $null
}

Stop-Process -Name "IronSight" -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null

foreach ($f in @("IronSight.exe", "ironsight-cli.exe", "ironsight.ico", "ironsight.svg", "README.md", "LICENSE")) {
    $src = Find-SourceFile $f
    if ($src) { Copy-Item -Force $src (Join-Path $InstallDir $f) }
}
Copy-Item -Force (Join-Path $ScriptDir "uninstall.ps1") (Join-Path $InstallDir "uninstall.ps1")

# Add to User PATH
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
if (-not $userPath) { $userPath = "" }
if ($userPath -notlike "*$InstallDir*") {
    $newPath = if ($userPath.Trim().Length -gt 0) { "$userPath;$InstallDir" } else { $InstallDir }
    [Environment]::SetEnvironmentVariable("Path", $newPath, "User")
}

# Create Start Menu & Desktop shortcuts
$WshShell = New-Object -ComObject WScript.Shell
$StartMenuDir = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
foreach ($lnkDir in @($StartMenuDir, [Environment]::GetFolderPath("Desktop"))) {
    $lnk = $WshShell.CreateShortcut((Join-Path $lnkDir "IronSight.lnk"))
    $lnk.TargetPath = Join-Path $InstallDir "IronSight.exe"
    $lnk.WorkingDirectory = $InstallDir
    $lnk.IconLocation = Join-Path $InstallDir "ironsight.ico"
    $lnk.Description = "IronSight Native Hardware Monitor & Diagnostics"
    $lnk.Save()
}

# Register per-user Installed Apps uninstall entry
$RegKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\IronSight"
New-Item -Path $RegKey -Force | Out-Null
Set-ItemProperty -Path $RegKey -Name "DisplayName" -Value "IronSight Hardware Monitor"
Set-ItemProperty -Path $RegKey -Name "DisplayVersion" -Value "1.0.0"
Set-ItemProperty -Path $RegKey -Name "Publisher" -Value "IronSight Open-Source Contributors"
Set-ItemProperty -Path $RegKey -Name "DisplayIcon" -Value (Join-Path $InstallDir "ironsight.ico")
Set-ItemProperty -Path $RegKey -Name "InstallLocation" -Value $InstallDir
Set-ItemProperty -Path $RegKey -Name "UninstallString" -Value "powershell.exe -ExecutionPolicy Bypass -File `"$(Join-Path $InstallDir 'uninstall.ps1')`""
Set-ItemProperty -Path $RegKey -Name "NoModify" -Value 1 -Type DWord
Set-ItemProperty -Path $RegKey -Name "NoRepair" -Value 1 -Type DWord

Write-Host "IronSight installed successfully to $InstallDir" -ForegroundColor Green
