<#
.SYNOPSIS
    Cleanly uninstalls per-user IronSight installation.
#>
$ErrorActionPreference = "SilentlyContinue"
$InstallDir = Join-Path $env:LOCALAPPDATA "IronSight"

Stop-Process -Name "IronSight" -Force
Start-Sleep -Milliseconds 300

# Remove shortcuts
Remove-Item -Force (Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\IronSight.lnk")
Remove-Item -Force (Join-Path ([Environment]::GetFolderPath("Desktop")) "IronSight.lnk")

# Remove from User PATH
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
if ($userPath) {
    $parts = $userPath.Split(';') | Where-Object { $_ -and ($_ -ne $InstallDir) }
    [Environment]::SetEnvironmentVariable("Path", ($parts -join ';'), "User")
}

# Remove Installed Apps entry
Remove-Item -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\IronSight" -Recurse -Force

# Remove program binaries (keeps telemetry/config only if user prefers; remove install dir)
if (Test-Path $InstallDir) {
    Remove-Item -Recurse -Force $InstallDir
}
Write-Host "IronSight has been uninstalled." -ForegroundColor Green
