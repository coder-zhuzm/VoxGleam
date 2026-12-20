#requires -Version 5.1
# Offline fixture: parses the local recipe and calls only its pure project check.
# No network, toolchain discovery, build, process launch, device or permission API.
[CmdletBinding()]param()
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$recipe=Join-Path $PSScriptRoot 'build-win-consent.ps1'
$tokens=$null; $errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile($recipe,[ref]$tokens,[ref]$errors)
if ($errors.Count) { throw "Recipe failed parsing: $($errors[0].Message)" }
$defs=@($ast.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and
  $n.Name -ceq 'Assert-PairedReviewDesktopProject'},$true))
if ($defs.Count -ne 1) { throw 'Expected one project checker.' }
. ([scriptblock]::Create($defs[0].Extent.Text))

$tmp=Join-Path ([IO.Path]::GetTempPath()) ('vg-pair-project-'+[guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Path $tmp
$file=Join-Path $tmp 'VoxGleamDesktop.vcxproj'
$release='''$(Configuration)|$(Platform)''==''Release|x64'''
$debug='''$(Configuration)|$(Platform)''==''Debug|x64'''
$base=@('VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=1','VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW=1',
 'VOXGLEAM_WIN_MIC_CONSENT_HOST=1','VOXGLEAM_WIN_EXACT_CONSENT_ROW=1','VOXGLEAM_WIN_DESTINATION_READ_REVIEW=1',
 'VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW=1')
function New-DefinitionGroup([string]$condition,[string[]]$values) {
  return ('<ItemDefinitionGroup Condition="'+$condition+'"><ClCompile><PreprocessorDefinitions>'+
    ($values -join ';')+';%(PreprocessorDefinitions)</PreprocessorDefinitions></ClCompile></ItemDefinitionGroup>')
}
function Case([string]$name,[string]$body,[bool]$shouldPass) {
  [IO.File]::WriteAllText($file,('<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">'+$body+'</Project>'))
  $passed=$true
  try { Assert-PairedReviewDesktopProject $file } catch { $passed=$false }
  if ($passed -ne $shouldPass) { throw "Unexpected result: $name" }
  Write-Output "PASS $name"
}
try {
  $ok=New-DefinitionGroup $release $base
  Case 'exact Release x64 with a separate Debug group' ($ok+(New-DefinitionGroup $debug @('FOO'))) $true
  Case 'space around comparison operator' (New-DefinitionGroup ($release.Replace('==',' == ')) $base) $true
  Case 'space inside the configuration name must not match' (New-DefinitionGroup ($release.Replace('Release','Re lease')) $base) $false
  Case 'only Debug has the options' ((New-DefinitionGroup $release @('FOO'))+(New-DefinitionGroup $debug $base)) $false
  Case 'duplicated Release group' ($ok+$ok) $false
  Case 'Win32 configuration' (New-DefinitionGroup ($release.Replace('x64','Win32')) $base) $false
  Case 'missing paired pane' (New-DefinitionGroup $release $base[0..4]) $false
  Case 'pair disabled' (New-DefinitionGroup $release ($base[0..4]+@('VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW=0'))) $false
  Case 'ambiguous value for permission host' (New-DefinitionGroup $release ($base+@('VOXGLEAM_WIN_MIC_CONSENT_HOST=0'))) $false
  Case 'injected fixture not product' (New-DefinitionGroup $release ($base+@('VOXGLEAM_WIN_MIC_CONSENT_FIXTURE=1'))) $false
} finally {
  if ([IO.File]::Exists($file)) { [IO.File]::Delete($file) }
  [IO.Directory]::Delete($tmp)
}
