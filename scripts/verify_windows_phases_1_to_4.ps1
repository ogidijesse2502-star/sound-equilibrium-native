<#
.SYNOPSIS
  Sound Equilibrium — Windows 10/11 Phases 1–4 Verification Script (Phase 5 Disabled)

.DESCRIPTION
  Validates the Sound Equilibrium repository root before creating any logs or running
  commands, checks Windows 10/11 prerequisites, runs available native MSVC/CMake and
  Flutter automated checks, logs every executed command's stdout/stderr and exit code
  under <RepoRoot>\verification_logs\windows_<timestamp>\, and outputs separate manual
  hardware checklists for:
    (HW-A) 30-minute two-device clock-drift soak
    (HW-B) Microphone unplug/reconnect during active WAV recording
    (HW-C) Windows selected-output loopback capture-only (AUDCLNT_STREAMFLAGS_LOOPBACK)

  STRICT GUARANTEES:
  - Validates -RepoRoot (or discovered root) contains BOTH
    native/platform/windows/CMakeLists.txt AND app/pubspec.yaml BEFORE creating any
    directories, logs, or build artifacts.
  - Read-only audio device inventory ONLY; NEVER modifies Windows default audio devices.
  - Never enables or tests Phase 5 whole-computer virtual-endpoint processing.
  - Never marks skipped, blocked, or manual hardware checks as PASSED.
  - DLL staging is DISABLED by default, requires native build + native tests + Flutter
    analyze + Flutter unit tests + Flutter Windows Release build to ALL pass, and
    refuses to overwrite an existing destination DLL unless explicitly instructed via
    -ExistingDllAction.

  EXIT CODES:
    0 = All required automated checks ran and PASSED (manual hardware checks remain
        separately tracked as PENDING; exit 0 does NOT mean hardware checks passed).
    1 = One or more executed automated checks (or an explicitly requested DLL staging
        step) FAILED.
    2 = Blocked: invalid/unverified repository root, wrong host OS, or one or more
        required automated checks could not run due to missing tools/prerequisites
        (with zero executed check failures).

.PARAMETER RepoRoot
  Explicit path to the Sound Equilibrium repository root. Required when invoking this
  script from outside the repository (for example, from %USERPROFILE%\Downloads).
  Must contain native/platform/windows/CMakeLists.txt and app/pubspec.yaml.

.PARAMETER StageDllForRunner
  Optional switch (DISABLED by default). When set, stages
  build-win\Release\se_audio_engine.dll beside
  app\build\windows\x64\runner\Release\sound_equilibrium.exe ONLY AFTER the native
  build, native tests (se_native_tests.exe), Flutter analyze, Flutter unit tests, and
  Flutter Windows Release build ALL pass.

.PARAMETER ExistingDllAction
  Controls behavior when -StageDllForRunner is set and a destination se_audio_engine.dll
  already exists:
    Refuse             (default) Refuse to overwrite existing DLL and record FAILED.
    BackupAndOverwrite Back up existing DLL to se_audio_engine.dll.bak_<timestamp>, then copy.
    Overwrite          Explicitly overwrite existing DLL without backup.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\scripts\verify_windows_phases_1_to_4.ps1

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File "$env:USERPROFILE\Downloads\verify_windows_phases_1_to_4.ps1" -RepoRoot C:\src\sound_equilibrium

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\scripts\verify_windows_phases_1_to_4.ps1 -StageDllForRunner -ExistingDllAction BackupAndOverwrite
#>

[CmdletBinding()]
param(
  [string]$RepoRoot,
  [switch]$StageDllForRunner,
  [ValidateSet('Refuse', 'BackupAndOverwrite', 'Overwrite')]
  [string]$ExistingDllAction = 'Refuse'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Continue'

function Test-ValidRepoRoot {
  param([string]$CandidatePath)
  if ([string]::IsNullOrWhiteSpace($CandidatePath)) { return $false }
  if (-not (Test-Path -LiteralPath $CandidatePath -PathType Container)) { return $false }
  $winCmake = Join-Path $CandidatePath 'native\platform\windows\CMakeLists.txt'
  $appPubspec = Join-Path $CandidatePath 'app\pubspec.yaml'
  return (Test-Path -LiteralPath $winCmake -PathType Leaf) -and (Test-Path -LiteralPath $appPubspec -PathType Leaf)
}

function Resolve-ValidatedRepoRoot {
  param([string]$ExplicitRoot)

  if (-not [string]::IsNullOrWhiteSpace($ExplicitRoot)) {
    try {
      $resolved = (Resolve-Path -LiteralPath $ExplicitRoot -ErrorAction Stop).Path
    } catch {
      Write-Error "Invalid -RepoRoot '$ExplicitRoot': directory does not exist. No logs or build artifacts were created."
      return $null
    }
    if (-not (Test-ValidRepoRoot -CandidatePath $resolved)) {
      Write-Error "Invalid -RepoRoot '$resolved': required markers 'native/platform/windows/CMakeLists.txt' and 'app/pubspec.yaml' were not both found. No logs or build artifacts were created."
      return $null
    }
    return $resolved
  }

  # Reliable root discovery when -RepoRoot is omitted:
  # 1) Walk up from current working directory.
  $cursor = (Get-Location).Path
  while (-not [string]::IsNullOrWhiteSpace($cursor)) {
    if (Test-ValidRepoRoot -CandidatePath $cursor) {
      return (Resolve-Path -LiteralPath $cursor).Path
    }
    $parent = Split-Path -Path $cursor -Parent
    if ($parent -eq $cursor) { break }
    $cursor = $parent
  }

  # 2) Check script directory and its immediate parent (e.g. <repo>\scripts\).
  if (-not [string]::IsNullOrWhiteSpace($PSScriptRoot)) {
    foreach ($candidate in @($PSScriptRoot, (Split-Path -Path $PSScriptRoot -Parent))) {
      if (Test-ValidRepoRoot -CandidatePath $candidate) {
        return (Resolve-Path -LiteralPath $candidate).Path
      }
    }
  }

  Write-Error (
    "Could not locate a valid Sound Equilibrium repository root containing both " +
    "'native/platform/windows/CMakeLists.txt' and 'app/pubspec.yaml'. " +
    "If running from Downloads or another folder, pass -RepoRoot <actual repository path>. " +
    "No logs or build artifacts were created."
  )
  return $null
}

# Validate repository root BEFORE creating any directories, logs, or running commands.
$ValidatedRepoRoot = Resolve-ValidatedRepoRoot -ExplicitRoot $RepoRoot
if ([string]::IsNullOrWhiteSpace($ValidatedRepoRoot)) {
  exit 2
}

$Timestamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$LogDir = Join-Path $ValidatedRepoRoot (Join-Path 'verification_logs' "windows_$Timestamp")
New-Item -ItemType Directory -Path $LogDir -Force | Out-Null

$StepResults = New-Object System.Collections.Generic.List[object]

function Write-Section {
  param([string]$Title)
  Write-Host ''
  Write-Host ('=' * 78) -ForegroundColor Cyan
  Write-Host "  $Title" -ForegroundColor Cyan
  Write-Host ('=' * 78) -ForegroundColor Cyan
}

function Add-PendingStep {
  param(
    [string]$Id,
    [string]$Name,
    [string]$CommandDisplay,
    [string]$Reason,
    [bool]$BlockedByPrerequisite = $true
  )
  $entry = [PSCustomObject]@{
    id                      = $Id
    name                    = $Name
    command                 = $CommandDisplay
    status                  = 'PENDING'
    exit_code               = $null
    duration_s              = 0.0
    log_file                = $null
    blocked_by_prerequisite = $BlockedByPrerequisite
    note                    = $Reason
  }
  $StepResults.Add($entry) | Out-Null
  Write-Host "[PENDING] $Name -- $Reason" -ForegroundColor Yellow
}

function Invoke-LoggedStep {
  param(
    [string]$Id,
    [string]$Name,
    [string]$WorkingDirectory,
    [string]$Executable,
    [string[]]$Arguments
  )

  $logPath = Join-Path $LogDir "$Id.log"
  $cmdDisplay = "$Executable " + ($Arguments -join ' ')
  Write-Host "[RUN] $Name" -ForegroundColor White
  Write-Host "      cwd: $WorkingDirectory" -ForegroundColor DarkGray
  Write-Host "      cmd: $cmdDisplay" -ForegroundColor DarkGray

  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $exitCode = -1

  Push-Location -LiteralPath $WorkingDirectory
  try {
    "=== COMMAND: $cmdDisplay ===" | Out-File -FilePath $logPath -Encoding utf8
    "=== CWD: $WorkingDirectory ===" | Out-File -FilePath $logPath -Append -Encoding utf8
    "=== START_UTC: $((Get-Date).ToUniversalTime().ToString('o')) ===" | Out-File -FilePath $logPath -Append -Encoding utf8
    '' | Out-File -FilePath $logPath -Append -Encoding utf8

    # Keep captured command output out of this function's success-output stream.
    # Otherwise PowerShell returns both log lines and the exit code to callers,
    # making a successful step compare as a non-zero/array result.
    & $Executable @Arguments 2>&1 | Tee-Object -FilePath $logPath -Append | Out-Host
    $exitCode = $LASTEXITCODE
    if ($null -eq $exitCode) { $exitCode = 0 }
  } catch {
    $_ | Out-String | Out-File -FilePath $logPath -Append -Encoding utf8
    $exitCode = 1
  } finally {
    Pop-Location
    $sw.Stop()
  }

  $status = if ($exitCode -eq 0) { 'PASSED' } else { 'FAILED' }
  $color = if ($exitCode -eq 0) { 'Green' } else { 'Red' }
  $dur = [Math]::Round($sw.Elapsed.TotalSeconds, 2)

  '' | Out-File -FilePath $logPath -Append -Encoding utf8
  "=== END_UTC: $((Get-Date).ToUniversalTime().ToString('o')) | EXIT_CODE: $exitCode | DURATION_S: $dur ===" |
    Out-File -FilePath $logPath -Append -Encoding utf8

  Write-Host "[$status] $Name (exit=$exitCode, ${dur}s, log=$logPath)" -ForegroundColor $color

  $entry = [PSCustomObject]@{
    id                      = $Id
    name                    = $Name
    command                 = $cmdDisplay
    status                  = $status
    exit_code               = $exitCode
    duration_s              = $dur
    log_file                = $logPath
    blocked_by_prerequisite = $false
    note                    = if ($exitCode -eq 0) { 'Executed and exited 0.' } else { "Failed with exit code $exitCode." }
  }
  $StepResults.Add($entry) | Out-Null
  return $exitCode
}

function Capture-ReadOnlyAudioInventory {
  param([string]$Tag)
  $invPath = Join-Path $LogDir "audio_inventory_$Tag.txt"
  "=== READ-ONLY WINDOWS AUDIO DEVICE INVENTORY ($Tag) ===" | Out-File -FilePath $invPath -Encoding utf8
  "Timestamp UTC: $((Get-Date).ToUniversalTime().ToString('o'))" | Out-File -FilePath $invPath -Append -Encoding utf8
  "Note: Strictly read-only query. This script NEVER modifies Windows default audio devices." |
    Out-File -FilePath $invPath -Append -Encoding utf8
  '' | Out-File -FilePath $invPath -Append -Encoding utf8

  try {
    '--- Win32_SoundDevice ---' | Out-File -FilePath $invPath -Append -Encoding utf8
    Get-CimInstance Win32_SoundDevice |
      Select-Object Name, Manufacturer, Status, DeviceID |
      Format-Table -AutoSize | Out-String | Out-File -FilePath $invPath -Append -Encoding utf8
  } catch {
    "Win32_SoundDevice query unavailable: $_" | Out-File -FilePath $invPath -Append -Encoding utf8
  }

  try {
    '--- PnP AudioEndpoint (Status=OK) ---' | Out-File -FilePath $invPath -Append -Encoding utf8
    Get-PnpDevice -Class AudioEndpoint -Status OK -ErrorAction Stop |
      Select-Object FriendlyName, Status, InstanceId |
      Format-Table -AutoSize | Out-String | Out-File -FilePath $invPath -Append -Encoding utf8
  } catch {
    "Get-PnpDevice AudioEndpoint query unavailable: $_" | Out-File -FilePath $invPath -Append -Encoding utf8
  }

  return $invPath
}

Write-Section '1. Environment & Prerequisite Audit (Read-Only)'

$osInfo = [System.Environment]::OSVersion.VersionString
$isWindowsHost = ($env:OS -eq 'Windows_NT')
Write-Host "Host OS:        $osInfo (IsWindows=$isWindowsHost)"
Write-Host "Repo Root:      $ValidatedRepoRoot"
Write-Host "Log Directory:  $LogDir"
Write-Host "DLL Staging:    $(if ($StageDllForRunner) { "ENABLED (ExistingDllAction=$ExistingDllAction)" } else { 'DISABLED (default)' })"

$cmakeCmd = Get-Command cmake -ErrorAction SilentlyContinue
$flutterCmd = Get-Command flutter -ErrorAction SilentlyContinue
$dartCmd = Get-Command dart -ErrorAction SilentlyContinue
$clCmd = Get-Command cl -ErrorAction SilentlyContinue

$pf86 = ${env:ProgramFiles(x86)}
$vswherePath = if ($pf86) { Join-Path $pf86 'Microsoft Visual Studio\Installer\vswhere.exe' } else { $null }
$vs2022Install = $null
if ($isWindowsHost -and $vswherePath -and (Test-Path -LiteralPath $vswherePath)) {
  $vs2022Install = & $vswherePath -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
}

$winSdkDir = if ($pf86) { Join-Path $pf86 'Windows Kits\10\Include' } else { $null }
$winSdkVersions = @()
if ($isWindowsHost -and $winSdkDir -and (Test-Path -LiteralPath $winSdkDir)) {
  $winSdkVersions = @(Get-ChildItem -LiteralPath $winSdkDir -Directory | Select-Object -ExpandProperty Name | Sort-Object)
}

$prereqSummary = [ordered]@{
  timestamp_utc         = (Get-Date).ToUniversalTime().ToString('o')
  repo_root             = $ValidatedRepoRoot
  host_os               = $osInfo
  is_windows            = $isWindowsHost
  cmake_found           = [bool]$cmakeCmd
  cmake_path            = if ($cmakeCmd) { $cmakeCmd.Source } else { $null }
  vs2022_vc_tools_path  = $vs2022Install
  cl_in_path            = [bool]$clCmd
  windows_sdk_versions  = $winSdkVersions
  flutter_found         = [bool]$flutterCmd
  flutter_path          = if ($flutterCmd) { $flutterCmd.Source } else { $null }
  dart_found            = [bool]$dartCmd
  dart_path             = if ($dartCmd) { $dartCmd.Source } else { $null }
  stage_dll_requested   = [bool]$StageDllForRunner
  existing_dll_action   = $ExistingDllAction
  phase5_virtual_route  = 'CONSENT-GATED SOURCE IMPLEMENTED; HARDWARE VALIDATION PENDING'
  modifies_os_defaults  = $false
}

$prereqPath = Join-Path $LogDir 'prerequisites.json'
$prereqSummary | ConvertTo-Json -Depth 4 | Out-File -FilePath $prereqPath -Encoding utf8

Write-Host "CMake:          $(if ($cmakeCmd) { $cmakeCmd.Source } else { 'MISSING' })"
Write-Host "VS 2022 C++:    $(if ($vs2022Install) { $vs2022Install } elseif ($clCmd) { 'cl.exe in PATH' } else { 'MISSING' })"
Write-Host "Windows 10 SDK: $(if ($winSdkVersions.Count -gt 0) { $winSdkVersions[-1] } else { 'MISSING' })"
Write-Host "Flutter SDK:    $(if ($flutterCmd) { $flutterCmd.Source } else { 'MISSING' })"
Write-Host "Dart SDK:       $(if ($dartCmd) { $dartCmd.Source } else { 'MISSING' })"

$preInvPath = $null
if ($isWindowsHost) {
  $preInvPath = Capture-ReadOnlyAudioInventory -Tag 'pre_run'
  Write-Host "Audio inventory (pre-run, read-only): $preInvPath"
} else {
  Write-Host 'Non-Windows host detected: Windows WASAPI build & audio inventory remain PENDING.' -ForegroundColor Yellow
}

Write-Section '2. Native Windows WASAPI DLL & C++17 Native Tests'

$buildWinDir = Join-Path $ValidatedRepoRoot 'build-win'
$dllPath = Join-Path $buildWinDir 'Release\se_audio_engine.dll'
$nativeTestsExe = Join-Path $buildWinDir 'Release\se_native_tests.exe'

$canBuildWindowsNative = $isWindowsHost -and [bool]$cmakeCmd -and ([bool]$vs2022Install -or [bool]$clCmd) -and ($winSdkVersions.Count -gt 0)

$nativeBuildPassed = $false
$nativeTestsPassed = $false

if (-not $canBuildWindowsNative) {
  $missing = @()
  if (-not $isWindowsHost) { $missing += 'Windows 10/11 host' }
  if (-not $cmakeCmd) { $missing += 'cmake' }
  if (-not ($vs2022Install -or $clCmd)) { $missing += 'Visual Studio 2022 C++ tools' }
  if ($winSdkVersions.Count -eq 0) { $missing += 'Windows 10/11 SDK' }
  $reason = 'Missing prerequisites: ' + ($missing -join ', ')
  Add-PendingStep -Id '01_cmake_configure' -Name 'CMake Configure (Windows x64)' -CommandDisplay 'cmake -S native/platform/windows -B build-win -G "Visual Studio 17 2022" -A x64' -Reason $reason -BlockedByPrerequisite $true
  Add-PendingStep -Id '02_cmake_build' -Name 'CMake Build Release (se_audio_engine.dll + se_native_tests.exe)' -CommandDisplay 'cmake --build build-win --config Release' -Reason $reason -BlockedByPrerequisite $true
  Add-PendingStep -Id '03_win_native_tests' -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' -CommandDisplay '.\build-win\Release\se_native_tests.exe' -Reason $reason -BlockedByPrerequisite $true
} else {
  $rcCfg = Invoke-LoggedStep -Id '01_cmake_configure' `
    -Name 'CMake Configure (Windows x64)' `
    -WorkingDirectory $ValidatedRepoRoot `
    -Executable $cmakeCmd.Source `
    -Arguments @('-S', 'native/platform/windows', '-B', 'build-win', '-G', 'Visual Studio 17 2022', '-A', 'x64')

  if ($rcCfg -eq 0) {
    $rcBuild = Invoke-LoggedStep -Id '02_cmake_build' `
      -Name 'CMake Build Release (se_audio_engine.dll + se_native_tests.exe)' `
      -WorkingDirectory $ValidatedRepoRoot `
      -Executable $cmakeCmd.Source `
      -Arguments @('--build', 'build-win', '--config', 'Release')

    if ($rcBuild -eq 0) {
      if ((Test-Path -LiteralPath $dllPath -PathType Leaf) -and (Test-Path -LiteralPath $nativeTestsExe -PathType Leaf)) {
        $nativeBuildPassed = $true
        $rcTests = Invoke-LoggedStep -Id '03_win_native_tests' `
          -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' `
          -WorkingDirectory (Split-Path -Path $nativeTestsExe -Parent) `
          -Executable $nativeTestsExe `
          -Arguments @()
        if ($rcTests -eq 0) {
          $nativeTestsPassed = $true
        }
      } else {
        $missingBinNote = "CMake build exited 0, but expected artifacts were missing ($dllPath / $nativeTestsExe)."
        $StepResults.Add([PSCustomObject]@{
          id                      = '03_win_native_tests'
          name                    = 'Run Windows Native Engine Tests (se_native_tests.exe)'
          command                 = '.\build-win\Release\se_native_tests.exe'
          status                  = 'FAILED'
          exit_code               = 1
          duration_s              = 0.0
          log_file                = $null
          blocked_by_prerequisite = $false
          note                    = $missingBinNote
        }) | Out-Null
        Write-Host "[FAILED] $missingBinNote" -ForegroundColor Red
      }
    } else {
      Add-PendingStep -Id '03_win_native_tests' -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' -CommandDisplay '.\build-win\Release\se_native_tests.exe' -Reason 'Not executed because CMake Release build failed.' -BlockedByPrerequisite $false
    }
  } else {
    Add-PendingStep -Id '02_cmake_build' -Name 'CMake Build Release (se_audio_engine.dll + se_native_tests.exe)' -CommandDisplay 'cmake --build build-win --config Release' -Reason 'Not executed because CMake configure failed.' -BlockedByPrerequisite $false
    Add-PendingStep -Id '03_win_native_tests' -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' -CommandDisplay '.\build-win\Release\se_native_tests.exe' -Reason 'Not executed because CMake configure failed.' -BlockedByPrerequisite $false
  }
}

Write-Section '3. Flutter Analysis, Unit Tests, Windows Desktop Build & Web Build'

$appDir = Join-Path $ValidatedRepoRoot 'app'
$flutterAnalyzePassed = $false
$flutterTestPassed = $false
$flutterWinBuildPassed = $false

if (-not $flutterCmd) {
  $reason = 'Missing prerequisite: Flutter SDK (flutter not found in PATH)'
  Add-PendingStep -Id '04_flutter_pub_get' -Name 'Flutter pub get' -CommandDisplay 'flutter pub get' -Reason $reason -BlockedByPrerequisite $true
  Add-PendingStep -Id '05_flutter_analyze' -Name 'Flutter analyze' -CommandDisplay 'flutter analyze' -Reason $reason -BlockedByPrerequisite $true
  Add-PendingStep -Id '06_flutter_test' -Name 'Flutter unit tests' -CommandDisplay 'flutter test' -Reason $reason -BlockedByPrerequisite $true
  Add-PendingStep -Id '07_flutter_build_windows' -Name 'Flutter build windows --release' -CommandDisplay 'flutter build windows --release' -Reason $reason -BlockedByPrerequisite $true
  Add-PendingStep -Id '08_flutter_build_web' -Name 'Flutter build web' -CommandDisplay 'flutter build web' -Reason $reason -BlockedByPrerequisite $true
} else {
  $rcPub = Invoke-LoggedStep -Id '04_flutter_pub_get' `
    -Name 'Flutter pub get' `
    -WorkingDirectory $appDir `
    -Executable $flutterCmd.Source `
    -Arguments @('pub', 'get')

  if ($rcPub -eq 0) {
    $rcAnalyze = Invoke-LoggedStep -Id '05_flutter_analyze' `
      -Name 'Flutter analyze' `
      -WorkingDirectory $appDir `
      -Executable $flutterCmd.Source `
      -Arguments @('analyze')
    if ($rcAnalyze -eq 0) { $flutterAnalyzePassed = $true }

    $rcTest = Invoke-LoggedStep -Id '06_flutter_test' `
      -Name 'Flutter unit tests' `
      -WorkingDirectory $appDir `
      -Executable $flutterCmd.Source `
      -Arguments @('test')
    if ($rcTest -eq 0) { $flutterTestPassed = $true }

    if ($isWindowsHost) {
      $rcWin = Invoke-LoggedStep -Id '07_flutter_build_windows' `
        -Name 'Flutter build windows --release' `
        -WorkingDirectory $appDir `
        -Executable $flutterCmd.Source `
        -Arguments @('build', 'windows', '--release')
      if ($rcWin -eq 0) { $flutterWinBuildPassed = $true }
    } else {
      Add-PendingStep -Id '07_flutter_build_windows' -Name 'Flutter build windows --release' -CommandDisplay 'flutter build windows --release' -Reason 'Missing prerequisite: Windows 10/11 host.' -BlockedByPrerequisite $true
    }

    $null = Invoke-LoggedStep -Id '08_flutter_build_web' `
      -Name 'Flutter build web' `
      -WorkingDirectory $appDir `
      -Executable $flutterCmd.Source `
      -Arguments @('build', 'web')
  } else {
    $reason = 'Not executed because flutter pub get failed.'
    Add-PendingStep -Id '05_flutter_analyze' -Name 'Flutter analyze' -CommandDisplay 'flutter analyze' -Reason $reason -BlockedByPrerequisite $false
    Add-PendingStep -Id '06_flutter_test' -Name 'Flutter unit tests' -CommandDisplay 'flutter test' -Reason $reason -BlockedByPrerequisite $false
    Add-PendingStep -Id '07_flutter_build_windows' -Name 'Flutter build windows --release' -CommandDisplay 'flutter build windows --release' -Reason $reason -BlockedByPrerequisite $false
    Add-PendingStep -Id '08_flutter_build_web' -Name 'Flutter build web' -CommandDisplay 'flutter build web' -Reason $reason -BlockedByPrerequisite $false
  }
}

Write-Section '4. Optional Runner DLL Staging (Disabled by Default)'

$runnerReleaseDir = Join-Path $appDir 'build\windows\x64\runner\Release'
$destDllPath = Join-Path $runnerReleaseDir 'se_audio_engine.dll'

$dllStagingResult = [ordered]@{
  requested           = [bool]$StageDllForRunner
  existing_dll_action = $ExistingDllAction
  status              = 'DISABLED'
  source_dll          = $dllPath
  destination_dll     = $destDllPath
  backup_dll          = $null
  note                = 'Staging disabled by default (pass -StageDllForRunner to enable).'
}

if (-not $StageDllForRunner) {
  Write-Host '[INFO] DLL staging is disabled by default (-StageDllForRunner not specified).' -ForegroundColor DarkGray
} elseif (-not ($nativeBuildPassed -and $nativeTestsPassed -and $flutterAnalyzePassed -and $flutterTestPassed -and $flutterWinBuildPassed)) {
  $unmet = @()
  if (-not $nativeBuildPassed) { $unmet += 'native DLL build' }
  if (-not $nativeTestsPassed) { $unmet += 'native tests (se_native_tests.exe)' }
  if (-not $flutterAnalyzePassed) { $unmet += 'Flutter analyze' }
  if (-not $flutterTestPassed) { $unmet += 'Flutter unit tests' }
  if (-not $flutterWinBuildPassed) { $unmet += 'Flutter Windows Release build' }
  $dllStagingResult.status = 'PENDING'
  $dllStagingResult.note = 'Staging skipped because required gates did not all pass: ' + ($unmet -join ', ') + '.'
  Write-Host "[PENDING] DLL staging skipped: $($dllStagingResult.note)" -ForegroundColor Yellow
} elseif (-not (Test-Path -LiteralPath $runnerReleaseDir -PathType Container)) {
  $dllStagingResult.status = 'FAILED'
  $dllStagingResult.note = "Destination runner directory does not exist: $runnerReleaseDir"
  Write-Host "[FAILED] $($dllStagingResult.note)" -ForegroundColor Red
} elseif (Test-Path -LiteralPath $destDllPath -PathType Leaf) {
  if ($ExistingDllAction -eq 'Refuse') {
    $dllStagingResult.status = 'FAILED'
    $dllStagingResult.note = "Refused to overwrite existing DLL at '$destDllPath'. Re-run with -ExistingDllAction BackupAndOverwrite or -ExistingDllAction Overwrite."
    Write-Host "[FAILED] $($dllStagingResult.note)" -ForegroundColor Red
  } elseif ($ExistingDllAction -eq 'BackupAndOverwrite') {
    try {
      $backupPath = "$destDllPath.bak_$Timestamp"
      Copy-Item -LiteralPath $destDllPath -Destination $backupPath -ErrorAction Stop
      Copy-Item -LiteralPath $dllPath -Destination $destDllPath -Force -ErrorAction Stop
      $dllStagingResult.status = 'PASSED'
      $dllStagingResult.backup_dll = $backupPath
      $dllStagingResult.note = "Backed up existing DLL to '$backupPath' and staged newly built DLL."
      Write-Host "[PASSED] $($dllStagingResult.note)" -ForegroundColor Green
    } catch {
      $dllStagingResult.status = 'FAILED'
      $dllStagingResult.note = "Backup/stage failed: $_"
      Write-Host "[FAILED] $($dllStagingResult.note)" -ForegroundColor Red
    }
  } else {
    try {
      Copy-Item -LiteralPath $dllPath -Destination $destDllPath -Force -ErrorAction Stop
      $dllStagingResult.status = 'PASSED'
      $dllStagingResult.note = "Explicitly overwrote existing DLL at '$destDllPath' (-ExistingDllAction Overwrite)."
      Write-Host "[PASSED] $($dllStagingResult.note)" -ForegroundColor Green
    } catch {
      $dllStagingResult.status = 'FAILED'
      $dllStagingResult.note = "Overwrite stage failed: $_"
      Write-Host "[FAILED] $($dllStagingResult.note)" -ForegroundColor Red
    }
  }
} else {
  try {
    Copy-Item -LiteralPath $dllPath -Destination $destDllPath -ErrorAction Stop
    $dllStagingResult.status = 'PASSED'
    $dllStagingResult.note = "Staged newly built DLL into '$destDllPath'."
    Write-Host "[PASSED] $($dllStagingResult.note)" -ForegroundColor Green
  } catch {
    $dllStagingResult.status = 'FAILED'
    $dllStagingResult.note = "Staging failed: $_"
    Write-Host "[FAILED] $($dllStagingResult.note)" -ForegroundColor Red
  }
}

if ($isWindowsHost) {
  $postInvPath = Capture-ReadOnlyAudioInventory -Tag 'post_run'
  Write-Host "Audio inventory (post-run, read-only): $postInvPath"
}

Write-Section '5. Writing Verification Summary & Separate Manual Hardware Checklists'

$failedSteps = @($StepResults | Where-Object { $_.status -eq 'FAILED' })
$pendingSteps = @($StepResults | Where-Object { $_.status -eq 'PENDING' })
$stagingFailed = ($dllStagingResult.status -eq 'FAILED')

$finalExitCode = 0
$overallAutomatedStatus = 'ALL_AUTOMATED_PASSED'
if ($failedSteps.Count -gt 0 -or $stagingFailed) {
  $finalExitCode = 1
  $overallAutomatedStatus = 'FAILED'
} elseif ($pendingSteps.Count -gt 0) {
  $finalExitCode = 2
  $overallAutomatedStatus = 'BLOCKED_PENDING_PREREQUISITES'
}

$summaryJsonPath = Join-Path $LogDir 'summary.json'
$summaryMdPath = Join-Path $LogDir 'summary.md'

$summaryPayload = [ordered]@{
  overall_automated_status = $overallAutomatedStatus
  exit_code                = $finalExitCode
  prerequisites            = $prereqSummary
  automated_steps          = $StepResults
  dll_staging              = $dllStagingResult
  manual_hardware_checks   = @(
    [ordered]@{ id = 'HW-A'; name = '30-minute two-device clock-drift soak'; status = 'PENDING (manual physical-device check; separate from CI/automated results)' },
    [ordered]@{ id = 'HW-B'; name = 'Microphone unplug/reconnect during active WAV recording'; status = 'PENDING (manual physical-device check; separate from CI/automated results)' },
    [ordered]@{ id = 'HW-C'; name = 'Selected-output WASAPI loopback capture-only (zero echo/replay)'; status = 'PENDING (manual physical-device check; separate from CI/automated results)' },
    [ordered]@{ id = 'HW-D'; name = 'Phase 5 virtual endpoint live routing, bypass, device loss, recovery, switching and restoration'; status = 'PENDING (manual physical-device check; explicit consent required; separate from CI/automated results)' }
  )
}
$summaryPayload | ConvertTo-Json -Depth 6 | Out-File -FilePath $summaryJsonPath -Encoding utf8

$mdLines = New-Object System.Collections.Generic.List[string]
$mdLines.Add('# Sound Equilibrium — Windows Verification Run Summary')
$mdLines.Add('')
$mdLines.Add("- **Timestamp (UTC):** $($prereqSummary.timestamp_utc)")
$mdLines.Add("- **Validated Repo Root:** $ValidatedRepoRoot")
$mdLines.Add("- **Host OS:** $osInfo")
$mdLines.Add("- **Overall Automated Status:** **$overallAutomatedStatus** (script exit code: ``$finalExitCode``)")
$mdLines.Add('- **Windows Default Audio Devices:** Read-only audit only (never modified by script or WASAPI adapter)')
$mdLines.Add('- **Phase 5 Whole-Computer Processing:** Consent-gated source implemented; physical-device validation pending (not a production qualification).')
$mdLines.Add('')
$mdLines.Add('## Part 1 — Automated Build & Test Results (Separate from Physical-Device Checks)')
$mdLines.Add('')
$mdLines.Add('| Step | Status | Exit Code | Duration (s) | Command | Log / Note |')
$mdLines.Add('|---|---|---:|---:|---|---|')
foreach ($r in $StepResults) {
  $ec = if ($null -eq $r.exit_code) { '-' } else { "$($r.exit_code)" }
  $lf = if ($null -eq $r.log_file) { $r.note } else { Split-Path -Path $r.log_file -Leaf }
  $mdLines.Add("| $($r.name) | **$($r.status)** | $ec | $($r.duration_s) | ``$($r.command)`` | $lf |")
}
$mdLines.Add('')
$mdLines.Add("### Optional Runner DLL Staging")
$mdLines.Add("- **Status:** **$($dllStagingResult.status)** (Requested=$($dllStagingResult.requested), ExistingDllAction=$($dllStagingResult.existing_dll_action))")
$mdLines.Add("- **Details:** $($dllStagingResult.note)")
$mdLines.Add('')
$mdLines.Add('## Part 2 — Separate Manual Physical-Device Hardware Checks (ALL PENDING — NOT Automated)')
$mdLines.Add('')
$mdLines.Add('> **Important:** Automated exit code `0` covers Part 1 (compilation and unit tests) ONLY. None of the physical-device checks below are automated or passed by this script.')
$mdLines.Add('')
$mdLines.Add('Before running Part 2, confirm `se_audio_engine.dll` is present beside `app\build\windows\x64\runner\Release\sound_equilibrium.exe` (via `-StageDllForRunner` with an explicit overwrite policy if a prior DLL exists). Record your current Windows Default Input and Default Output devices in Windows Sound Settings before starting and verify after each check that they remain **unchanged**.')
$mdLines.Add('')
$mdLines.Add('### Manual Check HW-A — 30-Minute Two-Device Clock-Drift Soak (Status: PENDING)')
$mdLines.Add('1. Connect **two physically separate audio devices** (e.g., USB microphone as input + motherboard/HDMI/headset speakers as physical output; do not use virtual cables).')
$mdLines.Add('2. Launch Sound Equilibrium -> **Live Balance** -> select **Windows Mic / Line-In -> Live DSP** and select both physical devices.')
$mdLines.Add('3. Record enumerated device names, declared sample rates, and `IAudioClient3` periods. Confirm the Phase 5 virtual route is available only after explicit per-session consent; do not perform a system-wide default-device switch during this check.')
$mdLines.Add('4. Start the live stream. Verify input/output meters, instant unity **Bypass**, **Loudness-Matched A/B**, and processed playback.')
$mdLines.Add('5. Run continuously for **30 minutes**. At `t = 1 min`, `15 min`, and `30 min`, record the observed `MeterPanel` telemetry:')
$mdLines.Add('   - `Ring: <fill>/<capacity>` — compare against the stream''s runtime-configured target (`clamp(max(cap_period + ren_period + 512, 32 ms @ engine_rate), 512, 6144)` inside the `16,384`-frame ring in `se_wasapi_adapter.cpp`); confirm occupancy remains bounded without monotonic drift toward empty or full.')
$mdLines.Add('   - `Drift: <+/-ppm>` — note that `ClockDriftController` hard-clamps correction to `[-500, +500] ppm` by design; record actual steady-state ppm and verify it does not pin at the `±500 ppm` clamp on healthy consumer hardware.')
$mdLines.Add('   - `Overruns`, `Dropped`, `Underruns`, and `XRuns` — record exact counts and any correlation with OS load.')
$mdLines.Add('   - Audible observations (dropouts, clicks, pitch instability, noise-gate pumping).')
$mdLines.Add('6. Stop the stream and confirm Windows Default Input and Default Output devices remain **unchanged**.')
$mdLines.Add('')
$mdLines.Add('### Manual Check HW-B — Microphone Unplug / Reconnect During Active WAV Recording (Status: PENDING)')
$mdLines.Add('1. Select **Windows Mic / Line-In -> Live DSP** with a removable USB microphone.')
$mdLines.Add('2. Open **Recordings** -> choose **Paired (Raw + Processed)**, `24-bit PCM WAV` (or `16-bit PCM WAV`), and click **Start Recording**. Speak or feed a steady source for ~10 seconds.')
$mdLines.Add('3. While recording is active, **physically unplug the USB microphone**.')
$mdLines.Add('4. Verify:')
$mdLines.Add('   - App UI remains responsive (no freeze/deadlock); stream state transitions cleanly through `Recovering (Bounded)` (bounded recovery cap `<= 3`) to `Device Lost`.')
$mdLines.Add('   - Writer thread finalizes BOTH `*_raw.wav` and `*_processed.wav` automatically without RT-thread I/O.')
$mdLines.Add('   - Both WAV files open and play cleanly in an external player (valid RIFF/WAVE header lengths, all committed audio prior to disconnect present).')
$mdLines.Add('   - Sidecar `.meta.json` records `"interruptedReason": "audio_device_disconnected"`, `"writeError": false`, and accurate `droppedFrames` / `queueOverflows`.')
$mdLines.Add('5. Reconnect the USB microphone, click **Refresh Devices**, restart live monitoring + recording, and confirm clean recovery without restarting the app.')
$mdLines.Add('')
$mdLines.Add('### Manual Check HW-C — Separate Windows Loopback Capture-Only Verification (Status: PENDING)')
$mdLines.Add('1. Play continuous music or speech to a physical Windows speaker/headphone output from any desktop media player.')
$mdLines.Add('2. In Sound Equilibrium -> **Live Balance** -> select **Windows Output Loopback (Capture & Record Only)** and select that playing physical output.')
$mdLines.Add('3. Verify no playback output selector is active and listen closely to the physical speakers: confirm **zero echo, zero doubled playback, and zero feedback** (`AUDCLNT_STREAMFLAGS_LOOPBACK` has no `IAudioRenderClient` path).')
$mdLines.Add('4. Record a 20-second clip containing **~10 seconds of playing audio + ~5 seconds of paused silence + ~5 seconds of resumed audio**.')
$mdLines.Add('5. Stop recording and verify the WAV file plays cleanly with expected timing across the silent gap and `.meta.json` records `"routeMode": "loopback_capture_only"` and `"outputDeviceName": "None"`.')
$mdLines.Add('6. Confirm Windows default audio devices remain **unchanged**.')

$mdLines | Out-File -FilePath $summaryMdPath -Encoding utf8

Write-Host ''
Write-Host "Overall Automated Status: $overallAutomatedStatus (exit=$finalExitCode)" -ForegroundColor $(if ($finalExitCode -eq 0) { 'Green' } elseif ($finalExitCode -eq 2) { 'Yellow' } else { 'Red' })
Write-Host "Summary Markdown:         $summaryMdPath" -ForegroundColor Green
Write-Host "Summary JSON:             $summaryJsonPath" -ForegroundColor Green
Write-Host ''
Write-Host 'Separate Manual Physical-Device Checks (ALL PENDING — NOT run by this script):' -ForegroundColor Yellow
Write-Host '  [HW-A] 30-minute two-device clock-drift soak'
Write-Host '  [HW-B] Microphone unplug/reconnect during active WAV recording'
Write-Host '  [HW-C] Selected-output WASAPI loopback capture-only (zero echo/replay)'

exit $finalExitCode
