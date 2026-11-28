<#
.SYNOPSIS
    Builds IronSight, runs all 10 automated test suites, and packages Windows release artifacts.
.DESCRIPTION
    Outputs into dist/:
      - IronSight-<Version>-win64.zip        (portable executable + CLI + install/uninstall scripts)
      - IronSight-Setup-<Version>-win64.exe  (if Inno Setup 6 ISCC.exe is installed)
      - SHA256SUMS.txt
#>
param(
    [string]$Version = "1.0.0",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$BuildDir = Join-Path $RepoRoot "build"
$DistDir  = Join-Path $RepoRoot "dist"
$StageDir = Join-Path $DistDir "IronSight-$Version-win64"

if (-not $SkipBuild) {
    Write-Host "==> Building and verifying IronSight..." -ForegroundColor Cyan
    & (Join-Path $RepoRoot "build.ps1") -Test
    if ($LASTEXITCODE -ne 0) { throw "Build or tests failed." }
}

New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

$FilesToCopy = @(
    @{ Src = Join-Path $BuildDir "IronSight.exe";                   Dst = "IronSight.exe" },
    @{ Src = Join-Path $BuildDir "ironsight-cli.exe";               Dst = "ironsight-cli.exe" },
    @{ Src = Join-Path $BuildDir "sample_plugin.dll";               Dst = "sample_plugin.dll" },
    @{ Src = Join-Path $RepoRoot "assets\ironsight.ico";            Dst = "ironsight.ico" },
    @{ Src = Join-Path $RepoRoot "assets\ironsight.svg";            Dst = "ironsight.svg" },
    @{ Src = Join-Path $RepoRoot "installer\windows\install.ps1";   Dst = "install.ps1" },
    @{ Src = Join-Path $RepoRoot "installer\windows\uninstall.ps1"; Dst = "uninstall.ps1" },
    @{ Src = Join-Path $RepoRoot "README.md";                       Dst = "README.md" },
    @{ Src = Join-Path $RepoRoot "LICENSE";                         Dst = "LICENSE" }
)

foreach ($f in $FilesToCopy) {
    if (-not (Test-Path $f.Src)) { throw "Missing release file: $($f.Src)" }
    Copy-Item -Force $f.Src (Join-Path $StageDir $f.Dst)
}

$ZipPath = Join-Path $DistDir "IronSight-$Version-win64.zip"
if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
Compress-Archive -Path "$StageDir\*" -DestinationPath $ZipPath -CompressionLevel Optimal
Write-Host "  [+] Created $ZipPath" -ForegroundColor Green

$IsccCandidates = @(
    "iscc.exe",
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
)
$Iscc = $null
foreach ($c in $IsccCandidates) {
    $cmd = Get-Command $c -ErrorAction SilentlyContinue
    if ($cmd) { $Iscc = $cmd.Source; break }
    if (Test-Path $c) { $Iscc = $c; break }
}

if ($Iscc) {
    Write-Host "==> Building Windows Setup EXE with Inno Setup..." -ForegroundColor Cyan
    & $Iscc "/DAppVersion=$Version" (Join-Path $RepoRoot "installer\windows\ironsight.iss")
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed." }
    Write-Host "  [+] Created IronSight-Setup-$Version-win64.exe" -ForegroundColor Green
} else {
    Write-Host "  [i] Inno Setup 6 not found; skipped .exe installer (portable ZIP + install.ps1 ready)." -ForegroundColor Yellow
}

Remove-Item -Recurse -Force $StageDir
$SumFile = Join-Path $DistDir "SHA256SUMS.txt"
Get-ChildItem -Path $DistDir -File | Where-Object { $_.Name -ne "SHA256SUMS.txt" } | ForEach-Object {
    $h = (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLower()
    "$h  $($_.Name)"
} | Set-Content -Path $SumFile -Encoding ASCII

Write-Host "`nRelease packaging complete! Artifacts in $DistDir :" -ForegroundColor Green
Get-ChildItem -Path $DistDir -File | Format-Table Name, Length -AutoSize
