[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][string]$Source,
  [Parameter(Mandatory=$true)][string]$Juce,
  [Parameter(Mandatory=$true)][string]$Ebur128,
  [Parameter(Mandatory=$true)][string]$Scratch,
  [switch]$Launch,
  [switch]$StaticRuntime,
  [switch]$ProjectSmoke,
  [switch]$RackProbe,
  [switch]$Vst3ScanWorker,
  [switch]$WasapiSilentLink,
  [switch]$DeviceCandidateSuite,
  [switch]$OwnStoppedPluginFixture,
  [switch]$OutputClockMatrix
)
$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) { throw 'Native Windows required; no emulation.' }
function Run-Checked([string]$Name, [string[]]$ArgList) {
  & $Name @ArgList
  if ($LASTEXITCODE -ne 0) { throw "$Name exited $LASTEXITCODE" }
}
function Check-Pin([string]$Dir, [string]$Pin) {
  $actual = git -C "$Dir" rev-parse HEAD
  if ($LASTEXITCODE -ne 0 -or $actual -ne $Pin) { throw "Dependency HEAD not at pinned $Pin" }
  Run-Checked git @('-C', $Dir, 'diff', '--quiet', 'HEAD', '--')
}

$Source = (Resolve-Path -LiteralPath $Source).Path
$Juce = (Resolve-Path -LiteralPath $Juce).Path
$Ebur128 = (Resolve-Path -LiteralPath $Ebur128).Path
Check-Pin $Juce 'd6181bde38d858c283c3b7bf699ce6340c050b5d'
Check-Pin $Ebur128 '67b33abe1558160ed76ada1322329b0e9e058b02'
if (Test-Path -LiteralPath $Scratch) { throw 'Select a fresh scratch directory.' }
$Scratch = (New-Item -ItemType Directory -Path $Scratch).FullName
$Build = Join-Path $Scratch 'build'
$MeterBuild = Join-Path $Scratch 'meter-build'
$MeterInstall = Join-Path $Scratch 'meter-install'
$Generator = @('-G', 'Visual Studio 17 2022', '-A', 'x64')
if ($StaticRuntime) {
  # Used for both the desktop build and its adjacent libebur128.dll.
  $Generator += @('-DCMAKE_POLICY_VERSION_MINIMUM=3.5', '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW',
    '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
    '-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/MAP /INCREMENTAL:NO /Brepro /OPT:REF /OPT:ICF',
    '-DCMAKE_SHARED_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /Brepro /OPT:REF /OPT:ICF')
}
if ($DeviceCandidateSuite -and !$WasapiSilentLink) {
  throw 'DeviceCandidateSuite requires the compile-only WASAPI target group.'
}
Run-Checked cmake (@('-S',$Ebur128,'-B',$MeterBuild, '-DBUILD_SHARED_LIBS=ON', '-DENABLE_TESTS=OFF') + $Generator)
Run-Checked cmake @('--build',$MeterBuild,'--config','Release','--target','ebur128','--parallel','2')
Run-Checked cmake @('--install',$MeterBuild,'--config','Release','--prefix',$MeterInstall)
$MeterDll = Join-Path $MeterInstall 'bin/ebur128.dll'
if (!(Test-Path -LiteralPath $MeterDll -PathType Leaf)) { throw 'Missing native ebur128.dll' }
Run-Checked cmake (@('-S',$Source,'-B',$Build,'-DBUILD_TESTING=ON','-DVOXGLEAM_TEST_OFFLINE=ON',
  '-DVOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=ON','-DVOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW=ON',
  '-DVOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST=ON','-DVOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW=ON',
  '-DVOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER=OFF','-DVOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC=OFF',
  '-DVOXGLEAM_BUILD_WINDOWS_CONSENT_HOST_FIXTURE=ON',
  '-DVOXGLEAM_BUILD_DESKTOP=ON','-DVOXGLEAM_BUILD_VST3=OFF',"-DVOXGLEAM_JUCE_SOURCE_DIR=$Juce", "-DVOXGLEAM_ENABLE_DESKTOP_SMOKE=$($ProjectSmoke.IsPresent)", "-DVOXGLEAM_BUILD_RACK_PROBE=$($RackProbe.IsPresent)", "-DVOXGLEAM_BUILD_VST3_SCAN_WORKER=$($Vst3ScanWorker.IsPresent)", "-DVOXGLEAM_VALIDATE_WASAPI_SILENT=$($WasapiSilentLink.IsPresent)",
  "-DVOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE=$($DeviceCandidateSuite.IsPresent)",
  "-DVOXGLEAM_VALIDATE_DEVICE_CANDIDATES=$($DeviceCandidateSuite.IsPresent)",
  "-DVOXGLEAM_BUILD_LOCAL_REVIEW_TOOLS=$($DeviceCandidateSuite.IsPresent)",
  "-DVOXGLEAM_TEST_OWN_WIN_VST3_HOST=$($OwnStoppedPluginFixture.IsPresent)",
  "-DVOXGLEAM_TEST_OUTPUT_CLOCK_MATRIX=$($OutputClockMatrix.IsPresent)",
  "-DVOXGLEAM_VALIDATE_WASAPI_MONITOR_LAB=$($DeviceCandidateSuite.IsPresent)") + $Generator)
if ($WasapiSilentLink) {
  $Targets = @('ALL_BUILD','vg_wasapi_silent_link_smoke')
  if ($DeviceCandidateSuite) { $Targets += 'vg_wasapi_monitor_link_smoke' }
  Run-Checked cmake (@('--build',$Build,'--config','Release','--parallel','2','--target') + $Targets)
  if ($DeviceCandidateSuite) { Write-Host 'PASS WASAPI monitor lab SDK link (compile-only; never started)' }
  Write-Host 'PASS WASAPI silent probe SDK link (compile-only; never started)'
} else {
  Run-Checked cmake @('--build',$Build,'--config','Release','--parallel','2')
}
$Desktop = Join-Path $Build 'apps/desktop/VoxGleamDesktop_artefacts/Release/VoxGleam.exe'
$Cli = Join-Path $Build 'Release/voxgleam.exe'
if (!(Test-Path -LiteralPath $Desktop -PathType Leaf) -or !(Test-Path -LiteralPath $Cli -PathType Leaf)) {
  throw 'Expected native desktop and CLI executables missing'
}
Copy-Item -LiteralPath $MeterDll -Destination (Split-Path $Desktop -Parent)
Copy-Item -LiteralPath $MeterDll -Destination (Split-Path $Cli -Parent)
Run-Checked ctest @('--test-dir',$Build,'-C','Release','--output-on-failure','--no-tests=error')

$cache=Join-Path $Build 'CMakeCache.txt'
foreach ($flag in @('VOXGLEAM_BUILD_DESKTOP','VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER','VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW','VOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST','VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW','VOXGLEAM_BUILD_WINDOWS_CONSENT_HOST_FIXTURE')) {
  if (!(Select-String -LiteralPath $cache -Pattern ("^"+$flag+":BOOL=ON$") -Quiet)) {throw "Missing exact profile option $flag"}
}
foreach ($flag in @('VOXGLEAM_ENABLE_DESKTOP_SMOKE','VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE','VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER','VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC')) {
  if (!(Select-String -LiteralPath $cache -Pattern ("^"+$flag+":BOOL=(OFF|FALSE)$") -Quiet)) {throw "Unexpected exact profile option $flag"}
}
$hit=@(Get-ChildItem -LiteralPath $Build -Recurse -File -Filter 'VoxGleam.map' | Where-Object {
  Select-String -LiteralPath $_.FullName -SimpleMatch '?developerPort@' -Quiet
})
if ($hit.Count -ne 1) { throw 'Cannot identify the same real desktop target consent link map.' }
$body=Get-Content -LiteralPath $hit[0].FullName -Raw
if ($body -notmatch '(?m)^\s*VoxGleam\s*\r?
Run-Checked python @((Join-Path $Source 'examples/make_demo.py'),$Fixture)
$Wav = Join-Path $Fixture 'take.wav'
$Original = (Get-FileHash -LiteralPath $Wav -Algorithm SHA256).Hash
$Out = Join-Path $Scratch 'fixture-session'
Run-Checked $Cli @('audition','--input',$Wav,'--out',$Out,'--seed','42','--goal','clarity')
$Report = Get-Content -LiteralPath (Join-Path $Out 'levels.json') -Raw | ConvertFrom-Json
$Tracks = @($Report.tracks)
$Loudness = @($Tracks | ForEach-Object { [double]$_.integratedLufs } | Sort-Object)
if ($Tracks.Count -lt 2 -or $Tracks.Count -gt 4 -or ($Loudness[-1] - $Loudness[0]) -gt 0.5 -or
    @($Tracks | Where-Object { [double]$_.truePeakDbtp -gt -1.0 }).Count -ne 0) {
  throw 'Synthetic blind audition failed Level/True Peak constraints'
}
if ($Launch) {
  # Run in a clean interactive session only. No device setup, no click automation,
  # no attaching to windows or PIDs that this script does not own.
  if (@(Get-Process -Name 'VoxGleam' -ErrorAction SilentlyContinue).Count -ne 0) {
    throw 'VoxGleam already running; use a fresh Windows session to avoid single-instance handoff.'
  }
  $Process = Start-Process -FilePath $Desktop -ArgumentList @('"' + $Wav + '"') -WorkingDirectory (Split-Path $Desktop -Parent) -PassThru
  try {
    $Seen = $false
    for ($i=0; $i -lt 80; $i++) {
      Start-Sleep -Milliseconds 250
      $Process.Refresh()
      if ($Process.HasExited) { throw "Desktop exited before window: $($Process.ExitCode)" }
      if ($Process.MainWindowHandle -ne [IntPtr]::Zero -and $Process.MainWindowTitle -match 'VoxGleam') { $Seen = $true; break }
    }
    if (!$Seen) { throw 'No VoxGleam main window appeared in 20s (session may be noninteractive)' }
    if (!$Process.CloseMainWindow() -or !$Process.WaitForExit(6000) -or $Process.ExitCode -ne 0) {
      throw 'VoxGleam did not close cleanly'
    }
    Write-Host 'PASS desktop native window opened and closed. No speaker or Studio One verification.'
  } finally {
    if (!$Process.HasExited) { Stop-Process -Id $Process.Id -Force }
    $Process.Dispose()
  }
} else {
  Write-Host 'Desktop linked only; native window launch not requested.'
}
if ($RackProbe) {
  Run-Checked (Join-Path $Build "Release/voxgleam-rack-probe.exe") @()
}
if ($ProjectSmoke) {
  $ProjectWav = Join-Path $Fixture 'synthetic-project.wav'
  Run-Checked python @('-c','import sys,wave; w=wave.open(sys.argv[1],"wb"); w.setparams((1,2,48000,0,"NONE","not compressed")); w.writeframes(b"\x00"*(2*48000*12)); w.close()',$ProjectWav)
  Run-Checked python @((Join-Path $Source 'tests/desktop/project_smoke.py'),$Desktop,$ProjectWav,(Join-Path $Scratch 'fixture-project'))
}
if ((Get-FileHash -LiteralPath $Wav -Algorithm SHA256).Hash -ne $Original) { throw 'Synthetic source changed' }
Get-FileHash -LiteralPath $Desktop,$MeterDll,$Cli,$Wav -Algorithm SHA256 | Format-Table Algorithm,Hash,Path -AutoSize
Write-Host 'PASS Windows desktop build + core tests + real CLI synthetic audition.'
 -or $body -notmatch 'windows_mic_consent_candidate\.obj' -or
    $body -notmatch 'nativeConsentHostPorts' -or $body -notmatch 'windows_capture_selector\.obj' -or
    $body -notmatch 'readNativeAfterRefresh') { throw 'Native consent and exact capture selector not proved in same target.' }
Write-Host 'PASS exact opt-in consent and exact capture selector proven in the same compiled desktop image.'
$consentFixtures=@(Get-ChildItem -LiteralPath $Build -Recurse -File -Filter 'VGConsentHostFixture.exe')
if ($consentFixtures.Count -ne 1) {throw 'Expected exactly one synthetic consent GUI fixture.'}
Run-Checked $consentFixtures[0].FullName @()
Write-Host 'PASS explicit pointer, exact selected row, stale and revoke evidence tested through injected ports only; no native prompt or device.'
$Fixture = Join-Path $Scratch 'synthetic'
Run-Checked python @((Join-Path $Source 'examples/make_demo.py'),$Fixture)
$Wav = Join-Path $Fixture 'take.wav'
$Original = (Get-FileHash -LiteralPath $Wav -Algorithm SHA256).Hash
$Out = Join-Path $Scratch 'fixture-session'
Run-Checked $Cli @('audition','--input',$Wav,'--out',$Out,'--seed','42','--goal','clarity')
$Report = Get-Content -LiteralPath (Join-Path $Out 'levels.json') -Raw | ConvertFrom-Json
$Tracks = @($Report.tracks)
$Loudness = @($Tracks | ForEach-Object { [double]$_.integratedLufs } | Sort-Object)
if ($Tracks.Count -lt 2 -or $Tracks.Count -gt 4 -or ($Loudness[-1] - $Loudness[0]) -gt 0.5 -or
    @($Tracks | Where-Object { [double]$_.truePeakDbtp -gt -1.0 }).Count -ne 0) {
  throw 'Synthetic blind audition failed Level/True Peak constraints'
}
if ($Launch) {
  # Run in a clean interactive session only. No device setup, no click automation,
  # no attaching to windows or PIDs that this script does not own.
  if (@(Get-Process -Name 'VoxGleam' -ErrorAction SilentlyContinue).Count -ne 0) {
    throw 'VoxGleam already running; use a fresh Windows session to avoid single-instance handoff.'
  }
  $Process = Start-Process -FilePath $Desktop -ArgumentList @('"' + $Wav + '"') -WorkingDirectory (Split-Path $Desktop -Parent) -PassThru
  try {
    $Seen = $false
    for ($i=0; $i -lt 80; $i++) {
      Start-Sleep -Milliseconds 250
      $Process.Refresh()
      if ($Process.HasExited) { throw "Desktop exited before window: $($Process.ExitCode)" }
      if ($Process.MainWindowHandle -ne [IntPtr]::Zero -and $Process.MainWindowTitle -match 'VoxGleam') { $Seen = $true; break }
    }
    if (!$Seen) { throw 'No VoxGleam main window appeared in 20s (session may be noninteractive)' }
    if (!$Process.CloseMainWindow() -or !$Process.WaitForExit(6000) -or $Process.ExitCode -ne 0) {
      throw 'VoxGleam did not close cleanly'
    }
    Write-Host 'PASS desktop native window opened and closed. No speaker or Studio One verification.'
  } finally {
    if (!$Process.HasExited) { Stop-Process -Id $Process.Id -Force }
    $Process.Dispose()
  }
} else {
  Write-Host 'Desktop linked only; native window launch not requested.'
}
if ($RackProbe) {
  Run-Checked (Join-Path $Build "Release/voxgleam-rack-probe.exe") @()
}
if ($ProjectSmoke) {
  $ProjectWav = Join-Path $Fixture 'synthetic-project.wav'
  Run-Checked python @('-c','import sys,wave; w=wave.open(sys.argv[1],"wb"); w.setparams((1,2,48000,0,"NONE","not compressed")); w.writeframes(b"\x00"*(2*48000*12)); w.close()',$ProjectWav)
  Run-Checked python @((Join-Path $Source 'tests/desktop/project_smoke.py'),$Desktop,$ProjectWav,(Join-Path $Scratch 'fixture-project'))
}
if ((Get-FileHash -LiteralPath $Wav -Algorithm SHA256).Hash -ne $Original) { throw 'Synthetic source changed' }
Get-FileHash -LiteralPath $Desktop,$MeterDll,$Cli,$Wav -Algorithm SHA256 | Format-Table Algorithm,Hash,Path -AutoSize
Write-Host 'PASS Windows desktop build + core tests + real CLI synthetic audition.'
