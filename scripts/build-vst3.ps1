# Invoke from a VS 2022 x64 developer PowerShell. No download or system install.
param(
  [Parameter(Mandatory = $true)][Alias("Juce")][string]$JuceDir,
  [string]$Pluginval = "",
  [Alias("Build")][string]$BuildDir = "build-vst3"
)
$ErrorActionPreference = "Stop"
function Invoke-Checked([string]$Program, [string[]]$Params) {
  & $Program @Params
  if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}
$Root = (Resolve-Path "$PSScriptRoot/..").Path
$Juce = (Resolve-Path $JuceDir).Path
$Rev = git -C $Juce rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $Rev -ne "d6181bde38d858c283c3b7bf699ce6340c050b5d") {
  throw "Expected a clean JUCE 8.0.8 checkout at d6181bde38d858c283c3b7bf699ce6340c050b5d."
}
Invoke-Checked "git" @("-C",$Juce,"diff","--quiet","HEAD","--")
Invoke-Checked "cmake" @("-S",$Root,"-B",$BuildDir,"-G","Visual Studio 17 2022","-A","x64",
  "-DBUILD_TESTING=ON","-DVOXGLEAM_TEST_OFFLINE=OFF","-DVOXGLEAM_BUILD_VST3=ON","-DVOXGLEAM_JUCE_SOURCE_DIR=$Juce")
Invoke-Checked "cmake" @("--build",$BuildDir,"--config","Release","--target","VoxGleamPlugin_VST3","vg_plugin_controls")
Invoke-Checked "ctest" @("--test-dir",$BuildDir,"-C","Release","--output-on-failure","--no-tests=error","-R","^vg_plugin_controls$")
$Bundle = (Resolve-Path "$BuildDir/plugins/vst3/VoxGleamPlugin_artefacts/Release/VST3/VoxGleam.vst3").Path
if ($Pluginval) {
  Invoke-Checked $Pluginval @("--strictness-level","5","--validate",$Bundle)
} else { Write-Warning "pluginval skipped. Supply -Pluginval with the executable location." }
Write-Host "Built locally, NOT installed: $Bundle"
