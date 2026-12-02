<#
.SYNOPSIS
  Build and package the runnable Sound Equilibrium Windows 10/11 (x64) desktop app.

.DESCRIPTION
  Builds the Flutter Windows Release executable (sound_equilibrium.exe) together with
  the bundled native C++17 / WASAPI audio engine (se_audio_engine.dll) via the tracked
  app\windows\CMakeLists.txt runner, verifies all required runtime files are present,
  and packages a clean self-contained folder + ZIP archive under <RepoRoot>\dist\.

  SAFETY GUARANTEES:
  - Never changes Windows default input or output audio devices.
  - Includes consent-gated Phase 5 virtual audio routing; physical validation remains pending.
  - Does not run test suites, publish, or modify remote repositories.

.PARAMETER RepoRoot
  Optional explicit path to the Sound Equilibrium repository root. If omitted,
  auto-discovers the repository from the current directory or script location.

.PARAMETER OutputDir
  Optional output folder for the packaged app. Defaults to
  <RepoRoot>\dist\SoundEquilibrium-windows-x64.

.PARAMETER NoZip
  Skip creating the portable .zip archive alongside the packaged folder.

.PARAMETER Launch
  Launch sound_equilibrium.exe from the packaged folder immediately after packaging.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\scripts\build_windows_app.ps1

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\scripts\build_windows_app.ps1 -Launch
#>

[CmdletBinding()]
param(
  [string]$RepoRoot,
  [string]$OutputDir,
  [switch]$NoZip,
  [switch]$Launch
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Test-ValidRepoRoot {
  param([string]$Candidate)
  if ([string]::IsNullOrWhiteSpace($Candidate)) { return $false }
  if (-not (Test-Path -LiteralPath $Candidate -PathType Container)) { return $false }
  return (Test-Path -LiteralPath (Join-Path $Candidate 'app\pubspec.yaml') -PathType Leaf) -and
         (Test-Path -LiteralPath (Join-Path $Candidate 'app\windows\CMakeLists.txt') -PathType Leaf) -and
         (Test-Path -LiteralPath (Join-Path $Candidate 'native\platform\windows\CMakeLists.txt') -PathType Leaf)
}

function Resolve-RepoRoot {
  param([string]$Explicit)
  if (-not [string]::IsNullOrWhiteSpace($Explicit)) {
    $resolved = (Resolve-Path -LiteralPath $Explicit).Path
    if (-not (Test-ValidRepoRoot $resolved)) {
      throw "Invalid -RepoRoot '$resolved'. Expected app\pubspec.yaml, app\windows\CMakeLists.txt, and native\platform\windows\CMakeLists.txt."
    }
    return $resolved
  }

  $cursor = (Get-Location).Path
  while (-not [string]::IsNullOrWhiteSpace($cursor)) {
    if (Test-ValidRepoRoot $cursor) { return (Resolve-Path -LiteralPath $cursor).Path }
    $parent = Split-Path -Path $cursor -Parent
    if ($parent -eq $cursor) { break }
    $cursor = $parent
  }

  if (-not [string]::IsNullOrWhiteSpace($PSScriptRoot)) {
    foreach ($candidate in @($PSScriptRoot, (Split-Path -Path $PSScriptRoot -Parent))) {
      if (Test-ValidRepoRoot $candidate) { return (Resolve-Path -LiteralPath $candidate).Path }
    }
  }

  throw 'Could not locate Sound Equilibrium repository root. Run from inside the repo or pass -RepoRoot <path>.'
}

if ($env:OS -ne 'Windows_NT') {
  throw 'This script must be run on Windows 10 or Windows 11 (x64).'
}

$root = Resolve-RepoRoot -Explicit $RepoRoot
$appDir = Join-Path $root 'app'
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
  $OutputDir = Join-Path $root 'dist\SoundEquilibrium-windows-x64'
}

Write-Host '======================================================================' -ForegroundColor Cyan
Write-Host '  Sound Equilibrium — Windows x64 App Build & Package' -ForegroundColor Cyan
Write-Host '======================================================================' -ForegroundColor Cyan
Write-Host "Repo Root:      $root"
Write-Host "Package Output: $OutputDir"
Write-Host ''

# 1. Check required tools
$flutterCmd = Get-Command flutter -ErrorAction SilentlyContinue
if (-not $flutterCmd) {
  throw 'Flutter SDK not found in PATH. Install Flutter 3.32.x (stable) for Windows and add flutter\bin to PATH.'
}

$pf86 = ${env:ProgramFiles(x86)}
$vswhere = if ($pf86) { Join-Path $pf86 'Microsoft Visual Studio\Installer\vswhere.exe' } else { $null }
$vsInstall = $null
if ($vswhere -and (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
  $vsInstall = & $vswhere -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
}
if (-not $vsInstall -and -not (Get-Command cl -ErrorAction SilentlyContinue)) {
  throw 'Visual Studio 2022 with "Desktop development with C++" workload was not found.'
}

Write-Host '[1/4] Enabling Flutter Windows desktop target & fetching packages...' -ForegroundColor White
Push-Location -LiteralPath $appDir
try {
  & $flutterCmd.Source config --enable-windows-desktop
  if ($LASTEXITCODE -ne 0) { throw "flutter config failed with exit code $LASTEXITCODE" }

  & $flutterCmd.Source pub get
  if ($LASTEXITCODE -ne 0) { throw "flutter pub get failed with exit code $LASTEXITCODE" }

  Write-Host '[2/4] Building Release Windows app + bundled se_audio_engine.dll...' -ForegroundColor White
  & $flutterCmd.Source build windows --release
  if ($LASTEXITCODE -ne 0) { throw "flutter build windows --release failed with exit code $LASTEXITCODE" }
} finally {
  Pop-Location
}

# 2. Verify required release bundle files
$releaseDir = Join-Path $appDir 'build\windows\x64\runner\Release'
$requiredFiles = @(
  'sound_equilibrium.exe',
  'se_audio_engine.dll',
  'flutter_windows.dll',
  'data\icudtl.dat',
  'data\app.so'
)

Write-Host '[3/4] Verifying built release artifacts...' -ForegroundColor White
foreach ($rel in $requiredFiles) {
  $full = Join-Path $releaseDir $rel
  if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
    throw "Expected release artifact missing: $full"
  }
}
if (-not (Test-Path -LiteralPath (Join-Path $releaseDir 'data\flutter_assets') -PathType Container)) {
  throw "Expected flutter_assets directory missing in $releaseDir\data"
}

# 3. Package clean runnable folder + optional ZIP
Write-Host '[4/4] Packaging runnable Windows folder...' -ForegroundColor White
if (Test-Path -LiteralPath $OutputDir) {
  Remove-Item -LiteralPath $OutputDir -Recurse -Force
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
Copy-Item -Path (Join-Path $releaseDir '*') -Destination $OutputDir -Recurse -Force

# Remove build-only .lib / .exp / .pdb files if present so the runnable folder stays tidy
Get-ChildItem -LiteralPath $OutputDir -Include '*.lib', '*.exp', '*.pdb' -File -ErrorAction SilentlyContinue |
  Remove-Item -Force -ErrorAction SilentlyContinue

$launchNotes = @"
Sound Equilibrium — Portable Windows x64 Build
==============================================
Launch:
  Double-click sound_equilibrium.exe inside this folder (keep all DLLs and the data\ folder alongside it).

Included runtime files:
  - sound_equilibrium.exe   (Flutter desktop UI)
  - se_audio_engine.dll     (Native C++17 DSP + Windows WASAPI engine)
  - flutter_windows.dll     (Flutter runtime)
  - data\                   (AOT snapshot, ICU data, Flutter assets)

Important behavior & safety limits:
  - Windows Default Input/Output devices are NEVER modified.
  - Phase 5 virtual routing requires fresh explicit consent and selected endpoints; hardware validation remains pending.
  - Windows Output Loopback is capture/record-only (no live replay/echo path).
  - Settings & custom profiles are saved under %USERPROFILE%\.sound_equilibrium\app_data\
  - Recordings are saved by default under %USERPROFILE%\SoundEquilibriumRecordings\
"@
$launchNotes | Out-File -FilePath (Join-Path $OutputDir 'README-LAUNCH.txt') -Encoding utf8

$zipPath = "$OutputDir.zip"
if (-not $NoZip) {
  if (Test-Path -LiteralPath $zipPath -PathType Leaf) {
    Remove-Item -LiteralPath $zipPath -Force
  }
  Compress-Archive -Path (Join-Path $OutputDir '*') -DestinationPath $zipPath -CompressionLevel Optimal
}

Write-Host ''
Write-Host 'Build & packaging succeeded!' -ForegroundColor Green
Write-Host "  Runnable folder: $OutputDir" -ForegroundColor Green
Write-Host "  Executable:      $(Join-Path $OutputDir 'sound_equilibrium.exe')" -ForegroundColor Green
Write-Host "  Native Engine:   $(Join-Path $OutputDir 'se_audio_engine.dll')" -ForegroundColor Green
if (-not $NoZip) {
  Write-Host "  Portable ZIP:    $zipPath" -ForegroundColor Green
}

if ($Launch) {
  Write-Host ''
  Write-Host 'Launching Sound Equilibrium...' -ForegroundColor Cyan
  Start-Process -FilePath (Join-Path $OutputDir 'sound_equilibrium.exe') -WorkingDirectory $OutputDir
}
