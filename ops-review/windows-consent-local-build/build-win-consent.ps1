#requires -Version 5.1
# Fixed-source, local-only Windows exact-input-row permission-check trial. Never launches the target.
[CmdletBinding(PositionalBinding=$false)]
param(
  [Parameter(Mandatory=$true)][switch]$BuildOnly,
  [switch]$PairedReview
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (!$BuildOnly -or [Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT -or
    !$([Environment]::Is64BitProcess) -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') {
  throw 'Use a native x64 Windows PowerShell process and -BuildOnly.'
}
$gitExe = (Get-Command git.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
$cmakeExe = (Get-Command cmake.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
function Invoke-Checked([string]$Program,[string[]]$Argv) {
  & $Program @Argv
  if ($LASTEXITCODE -ne 0) { throw "Failed ($LASTEXITCODE): $Program" }
}
$root = Join-Path ([IO.Path]::GetTempPath()) ('vg-consent-' + [guid]::NewGuid().ToString('N').Substring(0,12))
# No Force: fail if someone already occupied this name.
$null = New-Item -ItemType Directory -Path $root -ErrorAction Stop
$empty = (New-Item -ItemType Directory -Path (Join-Path $root 'empty')).FullName
$src = Join-Path $root 'src'
$juce = Join-Path $root 'juce'
$meter = Join-Path $root 'meter'
$mb = Join-Path $root 'mb'
$mi = Join-Path $root 'mi'
$build = Join-Path $root 'build'
$sourcePin='b81412513a661913012462e288a2a3c9c2ac6d8a'
# The legacy consent-only recipe stays reproducible. Never build a moving branch.
if ($PairedReview) { $sourcePin='915000fb554275b1afeb6e9eb54b8e4fcf9d9a1c' }
$jucePin='d6181bde38d858c283c3b7bf699ce6340c050b5d'
$meterPin='67b33abe1558160ed76ada1322329b0e9e058b02'
Write-Host "New build directory: $root"
function Get-PinnedSource([string]$Path,[string]$Url,[string]$Pin) {
  $cfg=@('-c',"core.hooksPath=$empty",'-c','protocol.allow=never','-c','protocol.https.allow=always',
         '-c','credential.helper=','-c','credential.interactive=never','-c','http.followRedirects=false')
  Invoke-Checked $gitExe ($cfg+@('init','--quiet',"--template=$empty",$Path))
  Invoke-Checked $gitExe ($cfg+@('-C',$Path,'fetch','--quiet','--no-tags','--depth=1','--no-recurse-submodules',$Url,$Pin))
  $fetched=& $gitExe -C $Path rev-parse --verify FETCH_HEAD
  if ($LASTEXITCODE -ne 0 -or $fetched -ne $Pin) { throw 'Source pin mismatch before checkout.' }
  Invoke-Checked $gitExe ($cfg+@('-C',$Path,'checkout','--quiet','--detach',$Pin))
  $head=& $gitExe -C $Path rev-parse --verify HEAD
  if ($LASTEXITCODE -ne 0 -or $head -ne $Pin) { throw 'Source pin mismatch after checkout.' }
}
Get-PinnedSource $src 'https://github.com/coder-zhuzm/VoxGleam.git' $sourcePin
Get-PinnedSource $juce 'https://github.com/juce-framework/JUCE.git' $jucePin
Get-PinnedSource $meter 'https://github.com/jiixyj/libebur128.git' $meterPin

$common=@('-G','Visual Studio 17 2022','-A','x64','-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded')
Invoke-Checked $cmakeExe (@('-S',$meter,'-B',$mb,'-DCMAKE_POLICY_DEFAULT_CMP0091=NEW',
  '-DCMAKE_POLICY_VERSION_MINIMUM=3.5','-DBUILD_SHARED_LIBS=ON','-DENABLE_TESTS=OFF')+$common)
Invoke-Checked $cmakeExe @('--build',$mb,'--config','Release','--target','ebur128','--parallel','2')
Invoke-Checked $cmakeExe @('--install',$mb,'--config','Release','--prefix',$mi)
$dll=Join-Path $mi 'bin\ebur128.dll'
if (!(Test-Path -LiteralPath $dll -PathType Leaf)) { throw 'Meter missing.' }

$profileFlags=@()
if ($PairedReview) {
  $profileFlags=@('-DVOXGLEAM_ENABLE_WINDOWS_DESTINATION_READ_REVIEW=ON',
                  '-DVOXGLEAM_ENABLE_WINDOWS_PAIRED_RECEIPT_PREVIEW=ON')
}
Invoke-Checked $cmakeExe (@('-S',$src,'-B',$build,'-DBUILD_TESTING=OFF',
  "-DVOXGLEAM_JUCE_SOURCE_DIR=$juce","-DVOXGLEAM_DESKTOP_EBUR128_DLL=$dll",
  '-DVOXGLEAM_BUILD_DESKTOP=ON','-DVOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=ON',
  '-DVOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST=ON','-DVOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW=ON',
  '-DVOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW=ON',
  '-DVOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE=OFF','-DVOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER=OFF',
  '-DVOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC=OFF','-DVOXGLEAM_ENABLE_DESKTOP_SMOKE=OFF',
  '-DVOXGLEAM_BUILD_WINDOWS_CONSENT_HOST_FIXTURE=OFF','-DVOXGLEAM_BUILD_VST3=OFF',
  '-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/MAP /INCREMENTAL:NO')+$common+$profileFlags)
# Verify Release|x64 on the *desktop* project, not a different configuration or
# the injected test fixture. This is build-profile evidence, never OS permission.
function Assert-PairedReviewDesktopProject([string]$ProjectFile) {
  [xml]$project=Get-Content -Raw -LiteralPath $ProjectFile
  $ns=[Xml.XmlNamespaceManager]::new($project.NameTable)
  $ns.AddNamespace('m','http://schemas.microsoft.com/developer/msbuild/2003')
  $cond='^\s*''\$\(Configuration\)\|\$\(Platform\)''\s*==\s*''Release\|x64''\s*$'
  $groups=@($project.SelectNodes('/m:Project/m:ItemDefinitionGroup',$ns) | Where-Object {
    $_.GetAttribute('Condition') -cmatch $cond
  })
  if ($groups.Count -ne 1) { throw 'Missing or ambiguous Release x64 desktop definition group.' }
  $defs=@($groups[0].SelectNodes('m:ClCompile/m:PreprocessorDefinitions',$ns))
  if ($defs.Count -ne 1) { throw 'Missing or ambiguous desktop compile definitions.' }
  $tokens=@($defs[0].InnerText.Split(';') | ForEach-Object { $_.Trim() })
  $required=@('VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER','VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW',
    'VOXGLEAM_WIN_MIC_CONSENT_HOST','VOXGLEAM_WIN_EXACT_CONSENT_ROW','VOXGLEAM_WIN_DESTINATION_READ_REVIEW',
    'VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW')
  foreach ($key in $required) {
    $hits=@($tokens | Where-Object { $_ -ceq $key -or $_.StartsWith($key+'=',[StringComparison]::Ordinal) })
    if ($hits.Count -ne 1 -or $hits[0] -cne ($key+'=1')) { throw "Required desktop define missing or ambiguous: $key" }
  }
  if (@($tokens | Where-Object { $_ -cmatch '^VOXGLEAM_WIN_MIC_CONSENT_FIXTURE(?:=|$)' }).Count -ne 0) {
    throw 'Paired preview may not use the injected consent fixture.'
  }
}
if ($PairedReview) {
  Assert-PairedReviewDesktopProject (Join-Path $build 'apps\desktop\VoxGleamDesktop.vcxproj')
}
Invoke-Checked $cmakeExe @('--build',$build,'--config','Release','--target','VoxGleamDesktop','--parallel','3')

$exe=Join-Path $build 'apps\desktop\VoxGleamDesktop_artefacts\Release\VoxGleam.exe'
$beside=Join-Path (Split-Path -Parent $exe) 'ebur128.dll'
function Get-X64Hash([string]$File,[bool]$IsDll) {
  $stream=[IO.File]::OpenRead($File)
  try {
    $br=[IO.BinaryReader]::new($stream)
    if ($stream.Length -lt 128 -or $br.ReadUInt16() -ne 0x5a4d) { throw 'Invalid DOS header.' }
    $stream.Position=60; $offset=$br.ReadUInt32()
    if ($offset -lt 64 -or $offset -gt $stream.Length-26) { throw 'Invalid PE offset.' }
    $stream.Position=$offset
    if ($br.ReadUInt32() -ne 0x4550 -or $br.ReadUInt16() -ne 0x8664) { throw 'Not an x64 PE.' }
    $stream.Position=$offset+22; $flags=$br.ReadUInt16()
    if (([bool]($flags -band 0x2000)) -ne $IsDll -or $br.ReadUInt16() -ne 0x20b) { throw 'Wrong PE role or format.' }
  } finally { $stream.Dispose() }
  return (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash
}
$exeHash=Get-X64Hash $exe $false
$dllHash=Get-X64Hash $beside $true
if ($dllHash -ne (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash) { throw 'Meter mismatch.' }
$hit=@(Get-ChildItem -LiteralPath $build -Recurse -File -Filter '*.map' | Where-Object {
  Select-String -LiteralPath $_.FullName -SimpleMatch '?developerPort@' -Quiet
})
if ($hit.Count -ne 1) { throw 'Cannot identify the unique target consent link map.' }
$body=Get-Content -LiteralPath $hit[0].FullName -Raw
if ($body -notmatch '(?m)^\s*VoxGleam\s*\r?$' -or $body -notmatch 'windows_mic_consent_candidate\.obj' -or
    $body -notmatch 'nativeConsentHostPorts' -or $body -notmatch 'windows_capture_selector\.obj' -or
    $body -notmatch 'readNativeAfterRefresh') { throw 'Native consent and exact capture selector not proved in the same target map.' }
$record=[ordered]@{profile='windows-x64-local-exact-row-consent-no-recording';source=$sourcePin;juce=$jucePin;meter=$meterPin;
  exeSha256=$exeHash;meterSha256=$dllHash;checks=@('x64 PE roles','matching local meter','native consent and exact capture selector in same target link map');
  notTested=@('launch','Windows microphone settings','actual permission','physical device','recording')}
if ($PairedReview) {
  $record['profile']='windows-x64-local-paired-review-readonly'
  $record['checks']+=@('Release|x64 VoxGleamDesktop: exact input, app permission host and read-only pair review defines; no injected fixture')
  $record['notTested']+=@('app package identity at runtime','same-capability recheck','selected endpoint activation','paired writer')
  Write-Host 'Private paired review: Start disabled. No OS consent or recording tested.'
}
$record | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath (Join-Path $root 'build-receipt.json') -Encoding UTF8
Write-Host "Build only. EXE not started; no device or permission request."
Write-Host "VoxGleam.exe: $exe"
Write-Host "Build receipt: $(Join-Path $root 'build-receipt.json')"
