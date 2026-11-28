<#
.SYNOPSIS
  Sound Equilibrium — Windows 10/11 Phases 1–4 Verification Script (Phase 5 Disabled)

.DESCRIPTION
  Checks Windows 10/11 prerequisites, runs available native MSVC/CMake and Flutter
  verification commands, records every command's stdout/stderr and exact exit code
  under verification_logs/windows_<timestamp>/, and writes a summary report plus
  separate manual hardware checklists for:
    (A) 30-minute two-device clock-drift soak
    (B) Microphone unplug/reconnect during active WAV recording
    (C) Windows selected-output loopback capture-only (AUDCLNT_STREAMFLAGS_LOOPBACK)

  STRICT GUARANTEES:
  - Read-only audio device inventory ONLY; NEVER modifies Windows default audio devices.
  - Never enables or tests Phase 5 whole-computer virtual-endpoint processing.
  - Never marks skipped, unavailable, or manual hardware checks as passed.

.PARAMETER StageDllForRunner
  Optional switch: if both se_audio_engine.dll and the Flutter Windows Release runner
  build succeed, copies se_audio_engine.dll next to sound_equilibrium.exe for manual
  hardware testing.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\scripts\verify_windows_phases_1_to_4.ps1
#>

[CmdletBinding()]
param(
  [switch]$StageDllForRunner
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Continue'

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Timestamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$LogDir = Join-Path $RepoRoot (Join-Path 'verification_logs' "windows_$Timestamp")
New-Item -ItemType Directory -Path $LogDir -Force | Out-Null

$StepResults = New-Object System.Collections.Generic.List[object]

function Write-Section {
  param([string]$Title)
  Write-Host ''
  Write-Host ('=' * 78) -ForegroundColor Cyan
  Write-Host "  $Title" -ForegroundColor Cyan
  Write-Host ('=' * 78) -ForegroundColor Cyan
}

function Add-SkippedStep {
  param(
    [string]$Id,
    [string]$Name,
    [string]$CommandDisplay,
    [string]$Reason
  )
  $entry = [PSCustomObject]@{
    id         = $Id
    name       = $Name
    command    = $CommandDisplay
    status     = 'PENDING'
    exit_code  = $null
    duration_s = 0.0
    log_file   = $null
    note       = $Reason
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

  Push-Location $WorkingDirectory
  try {
    "=== COMMAND: $cmdDisplay ===" | Out-File -FilePath $logPath -Encoding utf8
    "=== CWD: $WorkingDirectory ===" | Out-File -FilePath $logPath -Append -Encoding utf8
    "=== START_UTC: $((Get-Date).ToUniversalTime().ToString('o')) ===" | Out-File -FilePath $logPath -Append -Encoding utf8
    '' | Out-File -FilePath $logPath -Append -Encoding utf8

    & $Executable @Arguments 2>&1 | Tee-Object -FilePath $logPath -Append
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
    id         = $Id
    name       = $Name
    command    = $cmdDisplay
    status     = $status
    exit_code  = $exitCode
    duration_s = $dur
    log_file   = $logPath
    note       = if ($exitCode -eq 0) { 'Executed and exited 0.' } else { "Failed with exit code $exitCode." }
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
Write-Host "Repo Root:      $RepoRoot"
Write-Host "Log Directory:  $LogDir"

$cmakeCmd = Get-Command cmake -ErrorAction SilentlyContinue
$flutterCmd = Get-Command flutter -ErrorAction SilentlyContinue
$dartCmd = Get-Command dart -ErrorAction SilentlyContinue
$clCmd = Get-Command cl -ErrorAction SilentlyContinue

$pf86 = ${env:ProgramFiles(x86)}
$vswherePath = if ($pf86) { Join-Path $pf86 'Microsoft Visual Studio\Installer\vswhere.exe' } else { $null }
$vs2022Install = $null
if ($isWindowsHost -and $vswherePath -and (Test-Path $vswherePath)) {
  $vs2022Install = & $vswherePath -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
}

$winSdkDir = if ($pf86) { Join-Path $pf86 'Windows Kits\10\Include' } else { $null }
$winSdkVersions = @()
if ($isWindowsHost -and $winSdkDir -and (Test-Path $winSdkDir)) {
  $winSdkVersions = @(Get-ChildItem -Path $winSdkDir -Directory | Select-Object -ExpandProperty Name | Sort-Object)
}

$prereqSummary = [ordered]@{
  timestamp_utc         = (Get-Date).ToUniversalTime().ToString('o')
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
  phase5_virtual_route  = 'DISABLED / GATED (must remain 0)'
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
  Write-Host 'Non-Windows host detected: Windows WASAPI build & audio inventory will remain PENDING.' -ForegroundColor Yellow
}

Write-Section '2. Native Windows WASAPI DLL & C++17 Native Tests'

$buildWinDir = Join-Path $RepoRoot 'build-win'
$dllPath = Join-Path $buildWinDir 'Release\se_audio_engine.dll'
$nativeTestsExe = Join-Path $buildWinDir 'Release\se_native_tests.exe'

$canBuildWindowsNative = $isWindowsHost -and [bool]$cmakeCmd -and ([bool]$vs2022Install -or [bool]$clCmd) -and ($winSdkVersions.Count -gt 0)

$nativeBuildOk = $false
if (-not $canBuildWindowsNative) {
  $missing = @()
  if (-not $isWindowsHost) { $missing += 'Windows 10/11 host' }
  if (-not $cmakeCmd) { $missing += 'cmake' }
  if (-not ($vs2022Install -or $clCmd)) { $missing += 'Visual Studio 2022 C++ tools' }
  if ($winSdkVersions.Count -eq 0) { $missing += 'Windows 10/11 SDK' }
  $reason = 'Missing prerequisites: ' + ($missing -join ', ')
  Add-SkippedStep -Id '01_cmake_configure' -Name 'CMake Configure (Windows x64)' -CommandDisplay 'cmake -S native/platform/windows -B build-win -G "Visual Studio 17 2022" -A x64' -Reason $reason
  Add-SkippedStep -Id '02_cmake_build' -Name 'CMake Build Release (se_audio_engine.dll + se_native_tests.exe)' -CommandDisplay 'cmake --build build-win --config Release' -Reason $reason
  Add-SkippedStep -Id '03_win_native_tests' -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' -CommandDisplay '.\build-win\Release\se_native_tests.exe' -Reason $reason
} else {
  $rcCfg = Invoke-LoggedStep -Id '01_cmake_configure' `
    -Name 'CMake Configure (Windows x64)' `
    -WorkingDirectory $RepoRoot `
    -Executable $cmakeCmd.Source `
    -Arguments @('-S', 'native/platform/windows', '-B', 'build-win', '-G', 'Visual Studio 17 2022', '-A', 'x64')

  if ($rcCfg -eq 0) {
    $rcBuild = Invoke-LoggedStep -Id '02_cmake_build' `
      -Name 'CMake Build Release (se_audio_engine.dll + se_native_tests.exe)' `
      -WorkingDirectory $RepoRoot `
      -Executable $cmakeCmd.Source `
      -Arguments @('--build', 'build-win', '--config', 'Release')

    if ($rcBuild -eq 0 -and (Test-Path $dllPath) -and (Test-Path $nativeTestsExe)) {
      $nativeBuildOk = $true
      $null = Invoke-LoggedStep -Id '03_win_native_tests' `
        -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' `
        -WorkingDirectory (Split-Path $nativeTestsExe -Parent) `
        -Executable $nativeTestsExe `
        -Arguments @()
    } else {
      Add-SkippedStep -Id '03_win_native_tests' -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' -CommandDisplay '.\build-win\Release\se_native_tests.exe' -Reason 'Skipped because CMake Release build failed or binaries were not emitted.'
    }
  } else {
    Add-SkippedStep -Id '02_cmake_build' -Name 'CMake Build Release (se_audio_engine.dll + se_native_tests.exe)' -CommandDisplay 'cmake --build build-win --config Release' -Reason 'Skipped because CMake configure failed.'
    Add-SkippedStep -Id '03_win_native_tests' -Name 'Run Windows Native Engine Tests (se_native_tests.exe)' -CommandDisplay '.\build-win\Release\se_native_tests.exe' -Reason 'Skipped because CMake configure failed.'
  }
}

Write-Section '3. Flutter Analysis, Unit Tests, Windows Desktop Build & Web Build'

$appDir = Join-Path $RepoRoot 'app'
$flutterWinBuildOk = $false

if (-not $flutterCmd) {
  $reason = 'Missing prerequisite: Flutter SDK (flutter not found in PATH)'
  Add-SkippedStep -Id '04_flutter_pub_get' -Name 'Flutter pub get' -CommandDisplay 'flutter pub get' -Reason $reason
  Add-SkippedStep -Id '05_flutter_analyze' -Name 'Flutter analyze' -CommandDisplay 'flutter analyze' -Reason $reason
  Add-SkippedStep -Id '06_flutter_test' -Name 'Flutter unit tests' -CommandDisplay 'flutter test' -Reason $reason
  Add-SkippedStep -Id '07_flutter_build_windows' -Name 'Flutter build windows --release' -CommandDisplay 'flutter build windows --release' -Reason $reason
  Add-SkippedStep -Id '08_flutter_build_web' -Name 'Flutter build web' -CommandDisplay 'flutter build web' -Reason $reason
} else {
  $rcPub = Invoke-LoggedStep -Id '04_flutter_pub_get' `
    -Name 'Flutter pub get' `
    -WorkingDirectory $appDir `
    -Executable $flutterCmd.Source `
    -Arguments @('pub', 'get')

  if ($rcPub -eq 0) {
    $null = Invoke-LoggedStep -Id '05_flutter_analyze' `
      -Name 'Flutter analyze' `
      -WorkingDirectory $appDir `
      -Executable $flutterCmd.Source `
      -Arguments @('analyze')

    $null = Invoke-LoggedStep -Id '06_flutter_test' `
      -Name 'Flutter unit tests' `
      -WorkingDirectory $appDir `
      -Executable $flutterCmd.Source `
      -Arguments @('test')

    if ($isWindowsHost) {
      $rcWin = Invoke-LoggedStep -Id '07_flutter_build_windows' `
        -Name 'Flutter build windows --release' `
        -WorkingDirectory $appDir `
        -Executable $flutterCmd.Source `
        -Arguments @('build', 'windows', '--release')
      if ($rcWin -eq 0) { $flutterWinBuildOk = $true }
    } else {
      Add-SkippedStep -Id '07_flutter_build_windows' -Name 'Flutter build windows --release' -CommandDisplay 'flutter build windows --release' -Reason 'Requires Windows host.'
    }

    $null = Invoke-LoggedStep -Id '08_flutter_build_web' `
      -Name 'Flutter build web' `
      -WorkingDirectory $appDir `
      -Executable $flutterCmd.Source `
      -Arguments @('build', 'web')
  } else {
    $reason = 'Skipped because flutter pub get failed.'
    Add-SkippedStep -Id '05_flutter_analyze' -Name 'Flutter analyze' -CommandDisplay 'flutter analyze' -Reason $reason
    Add-SkippedStep -Id '06_flutter_test' -Name 'Flutter unit tests' -CommandDisplay 'flutter test' -Reason $reason
    Add-SkippedStep -Id '07_flutter_build_windows' -Name 'Flutter build windows --release' -CommandDisplay 'flutter build windows --release' -Reason $reason
    Add-SkippedStep -Id '08_flutter_build_web' -Name 'Flutter build web' -CommandDisplay 'flutter build web' -Reason $reason
  }
}

$runnerReleaseDir = Join-Path $appDir 'build\windows\x64\runner\Release'
if ($StageDllForRunner -and $nativeBuildOk -and $flutterWinBuildOk -and (Test-Path $runnerReleaseDir)) {
  Copy-Item -Path $dllPath -Destination (Join-Path $runnerReleaseDir 'se_audio_engine.dll') -Force
  Write-Host "[INFO] Staged se_audio_engine.dll into $runnerReleaseDir for manual hardware testing." -ForegroundColor Cyan
}

if ($isWindowsHost) {
  $postInvPath = Capture-ReadOnlyAudioInventory -Tag 'post_run'
  Write-Host "Audio inventory (post-run, read-only): $postInvPath"
}

Write-Section '4. Writing Verification Summary & Manual Hardware Checklists'

$summaryJsonPath = Join-Path $LogDir 'summary.json'
$summaryMdPath = Join-Path $LogDir 'summary.md'

$summaryPayload = [ordered]@{
  prerequisites = $prereqSummary
  steps         = $StepResults
  manual_hardware_checks = @(
    [ordered]@{ id = 'HW-A'; name = '30-minute two-device clock-drift soak'; status = 'PENDING (manual hardware test required)' },
    [ordered]@{ id = 'HW-B'; name = 'Microphone unplug/reconnect during active WAV recording'; status = 'PENDING (manual hardware test required)' },
    [ordered]@{ id = 'HW-C'; name = 'Selected-output WASAPI loopback capture-only (zero echo/replay)'; status = 'PENDING (manual hardware test required)' }
  )
}
$summaryPayload | ConvertTo-Json -Depth 6 | Out-File -FilePath $summaryJsonPath -Encoding utf8

$mdLines = New-Object System.Collections.Generic.List[string]
$mdLines.Add('# Sound Equilibrium — Windows Verification Run Summary')
$mdLines.Add('')
$mdLines.Add("- **Timestamp (UTC):** $($prereqSummary.timestamp_utc)")
$mdLines.Add("- **Host OS:** $osInfo")
$mdLines.Add('- **Windows Default Audio Devices:** Read-only audit only (never modified by script or WASAPI adapter)')
$mdLines.Add('- **Phase 5 Whole-Computer Processing:** DISABLED / GATED')
$mdLines.Add('')
$mdLines.Add('## Automated Command Results')
$mdLines.Add('')
$mdLines.Add('| Step | Status | Exit Code | Duration (s) | Command | Log |')
$mdLines.Add('|---|---|---:|---:|---|---|')
foreach ($r in $StepResults) {
  $ec = if ($null -eq $r.exit_code) { '-' } else { "$($r.exit_code)" }
  $lf = if ($null -eq $r.log_file) { $r.note } else { Split-Path $r.log_file -Leaf }
  $mdLines.Add("| $($r.name) | **$($r.status)** | $ec | $($r.duration_s) | ``$($r.command)`` | $lf |")
}
$mdLines.Add('')
$mdLines.Add('## Separate Manual Hardware Verification Steps (PENDING — Not Automated)')
$mdLines.Add('')
$mdLines.Add('Before running the manual checks below, ensure `build-win\Release\se_audio_engine.dll` is placed beside `app\build\windows\x64\runner\Release\sound_equilibrium.exe` (or re-run this script with `-StageDllForRunner`). Confirm in Windows Sound Settings what your current Default Input and Default Output devices are, and re-check after each test that they remain **unchanged**.')
$mdLines.Add('')
$mdLines.Add('### Manual Check A — 30-Minute Two-Device Clock-Drift Soak (Status: PENDING)')
$mdLines.Add('1. Connect **two physically separate audio devices** (e.g., USB microphone as input + motherboard/HDMI/headset speakers as physical output; avoid virtual cables).')
$mdLines.Add('2. Launch Sound Equilibrium -> **Live Balance** -> select **Windows Mic / Line-In -> Live DSP** and pick both physical devices.')
$mdLines.Add('3. Record enumerated device names, declared sample rates (`44.1` / `48 kHz`), and `IAudioClient3` periods. Confirm **Phase 5 Whole-Computer Live Processing** chip remains disabled.')
$mdLines.Add('4. Start the live stream. Verify input/output meters, instant unity **Bypass**, **Loudness-Matched A/B**, and processed playback.')
$mdLines.Add('5. Run continuously for **30 minutes**. At `t = 1 min`, `15 min`, and `30 min`, log from the `MeterPanel` badges:')
$mdLines.Add('   - `Ring: <fill>/<capacity>` (target ~`1536/16384` @ 48 kHz)')
$mdLines.Add('   - `Drift: <+/-ppm>` (must stay within `[-500, +500] ppm`)')
$mdLines.Add('   - `Overruns` / `Dropped` / `Underruns` / `XRuns`')
$mdLines.Add('   - Audible observations (clicks, dropouts, pitch warble, noise-gate pumping)')
$mdLines.Add('6. Stop the stream and confirm Windows Default Input and Default Output devices were **not changed**.')
$mdLines.Add('')
$mdLines.Add('### Manual Check B — Microphone Unplug / Reconnect During Active WAV Recording (Status: PENDING)')
$mdLines.Add('1. Select **Windows Mic / Line-In -> Live DSP** with a removable USB microphone.')
$mdLines.Add('2. Open **Recordings** -> choose **Paired (Raw + Processed)**, `24-bit PCM WAV` (or `16-bit PCM WAV`), and click **Start Recording**. Speak or feed a steady test tone for ~10 seconds.')
$mdLines.Add('3. While recording is active, **physically unplug the USB microphone**.')
$mdLines.Add('4. Verify:')
$mdLines.Add('   - App UI remains responsive (no freeze/deadlock); stream state transitions cleanly through `Recovering (Bounded)` (at most 3 attempts) to `Device Lost`.')
$mdLines.Add('   - Writer thread finalizes BOTH `*_raw.wav` and `*_processed.wav` automatically.')
$mdLines.Add('   - Both WAV files open and play cleanly in an external player (valid RIFF/WAVE header sizes, all committed audio up to disconnect present).')
$mdLines.Add('   - Sidecar `.meta.json` records `"interruptedReason": "audio_device_disconnected"`, `"writeError": false`, and accurate `droppedFrames` / `queueOverflows`.')
$mdLines.Add('5. Reconnect the USB microphone, click **Refresh Devices**, restart live monitoring + recording, and confirm clean recovery without restarting the app.')
$mdLines.Add('')
$mdLines.Add('### Manual Check C — Separate Windows Loopback Capture-Only Verification (Status: PENDING)')
$mdLines.Add('1. Play continuous music or speech to a physical Windows speaker/headphone output from any desktop media player.')
$mdLines.Add('2. In Sound Equilibrium -> **Live Balance** -> select **Windows Output Loopback (Capture & Record Only)** and select that playing physical output.')
$mdLines.Add('3. Verify no playback output selector is active and listen closely to the physical speakers: confirm **zero echo, zero doubled playback, and zero feedback** (`AUDCLNT_STREAMFLAGS_LOOPBACK` has no `IAudioRenderClient` path).')
$mdLines.Add('4. Record a 20-second clip that includes **~10 seconds of playing audio + ~5 seconds of paused silence + ~5 seconds of resumed audio**.')
$mdLines.Add('5. Stop recording and verify the WAV file plays cleanly with expected timing across the silent gap and `.meta.json` records `"routeMode": "loopback_capture_only"` and `"outputDeviceName": "None"`.')
$mdLines.Add('6. Confirm Windows default audio devices remain unchanged.')

$mdLines | Out-File -FilePath $summaryMdPath -Encoding utf8

Write-Host ''
Write-Host "Summary Markdown: $summaryMdPath" -ForegroundColor Green
Write-Host "Summary JSON:     $summaryJsonPath" -ForegroundColor Green
Write-Host ''
Write-Host 'Manual Hardware Checks (ALL PENDING until executed with physical Windows devices):' -ForegroundColor Yellow
Write-Host '  [HW-A] 30-minute two-device clock-drift soak'
Write-Host '  [HW-B] Microphone unplug/reconnect during active WAV recording'
Write-Host '  [HW-C] Selected-output WASAPI loopback capture-only (zero echo/replay)'

$failedCount = @($StepResults | Where-Object { $_.status -eq 'FAILED' }).Count
if ($failedCount -gt 0) {
  exit 1
}
exit 0
