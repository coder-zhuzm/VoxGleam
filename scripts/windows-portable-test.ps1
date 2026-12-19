[CmdletBinding()]
param(
  [Parameter(Mandatory=$true)][ValidatePattern('^[0-9a-f]{40}$')][string]$SourceSha,
  [Parameter(Mandatory=$true)][string]$Scratch,
  [switch]$VerifySourceOnly
)
$ErrorActionPreference = 'Stop'
function run([string]$exe,[string[]]$argList) {
  & $exe @argList
  if ($LASTEXITCODE -ne 0) { throw "$exe failed with $LASTEXITCODE" }
}
if (Test-Path -LiteralPath $Scratch) { throw 'Provide a fresh isolated scratch directory.' }
$work=(New-Item -ItemType Directory -Path $Scratch).FullName
$recipeRoot=(Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$recipeSha=git -C $recipeRoot rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $recipeSha -cnotmatch '^[a-f0-9]{40}$') { throw 'Missing fixed recipe git checkout.' }
run git @('-C',$recipeRoot,'diff','--quiet','HEAD','--','scripts/windows-desktop-cleanroom.ps1','scripts/windows-portable-test.ps1')
function fetchPinned([string]$folder,[string]$remote,[string]$revision) {
  run git @('init','-q',$folder)
  run git @('-C',$folder,'fetch','-q','--depth=1',$remote,$revision)
  run git @('-C',$folder,'checkout','-q','--detach','FETCH_HEAD')
  $actual=git -C $folder rev-parse HEAD
  if ($LASTEXITCODE -ne 0 -or $actual -ne $revision) { throw 'Dependency pin mismatch.' }
}
$os=Get-CimInstance -ClassName Win32_OperatingSystem
Write-Host "Runner OS: $($os.Caption) $($os.Version); architecture: $($os.OSArchitecture)"
if (![Environment]::Is64BitProcess) { throw 'Expected a native x64 PowerShell process.' }
$pin=$SourceSha
$src=Join-Path $work 'src'
run git @('init','-q',$src)
run git @('-C',$src,'remote','add','origin','https://github.com/coder-zhuzm/VoxGleam.git')
run git @('-C',$src,'config','remote.origin.promisor','true')
run git @('-C',$src,'config','remote.origin.partialclonefilter','blob:none')
# Do not fetch user-selected refs. Snapshot the trusted main history first.
$trustedRef='refs/remotes/origin/main'
run git @('-C',$src,'fetch','-q','--filter=blob:none','--no-tags','origin',"+refs/heads/main:$trustedRef")
$observedMain=git -C $src rev-parse "${trustedRef}^{commit}"
if ($LASTEXITCODE -ne 0 -or $observedMain -cnotmatch '^[a-f0-9]{40}$') { throw 'Cannot resolve the observed trusted main commit.' }
Write-Host "Observed trusted main: $observedMain"
# Search locally collected commit ancestry. Don't lazy-fetch candidate IDs from GitHub.
& git --no-lazy-fetch -C $src merge-base --is-ancestor $pin $observedMain 2>$null
if ($LASTEXITCODE -ne 0) { throw 'Rejected source SHA: not a commit reachable from observed main.' }
run git @('-C',$src,'checkout','-q','--detach',$pin)
$actual=git -C $src rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $actual -cne $pin) { throw 'Source checkout pin mismatch.' }
$tree=git -C $src rev-parse 'HEAD^{tree}'
if ($LASTEXITCODE -ne 0 -or $tree -cnotmatch '^[a-f0-9]{40}$') { throw 'Expected immutable source tree.' }
run git @('-C',$src,'diff','--quiet','HEAD','--')
Write-Host "Source HEAD: $pin; tree: $tree; recipe commit: $recipeSha"
if ($VerifySourceOnly) { return }
$j=Join-Path $work 'juce'
$e=Join-Path $work 'ebur128'
$s=Join-Path $work 'proof'
fetchPinned $j 'https://github.com/juce-framework/JUCE.git' 'd6181bde38d858c283c3b7bf699ce6340c050b5d'
fetchPinned $e 'https://github.com/jiixyj/libebur128.git' '67b33abe1558160ed76ada1322329b0e9e058b02'
$cleanroom=Join-Path $PSScriptRoot 'windows-desktop-cleanroom.ps1'
# One native build of the selected, explicit app-level consent QA profile; never request permission in CI.
& $cleanroom -Source $src -Juce $j -Ebur128 $e -Scratch $s -StaticRuntime
foreach ($cfg in @('build','meter-build')) {
  $cache=Join-Path $s "$cfg/CMakeCache.txt"
  if (!(Select-String -LiteralPath $cache -Pattern '^CMAKE_MSVC_RUNTIME_LIBRARY:[^=]+=MultiThreaded$' -Quiet)) {
    throw "Static CRT option not set in $cfg"
  }
}
$native=Join-Path $s 'build/apps/desktop/VoxGleamDesktop_artefacts/Release'
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Missing VS locator for import inspection.' }
$vs=(& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
$dump=(Get-ChildItem -Path (Join-Path $vs 'VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe') -File | Sort-Object FullName -Descending | Select-Object -First 1)
if (!$dump) { throw 'Missing native x64 import inspector.' }
foreach ($runtime in @('VoxGleam.exe','ebur128.dll')) {
  $bin=Join-Path $native $runtime
  $headers=& ($dump.FullName) /NOLOGO /HEADERS $bin
  if ($LASTEXITCODE -ne 0 -or !($headers | Select-String -Pattern '8664 machine \(x64\)')) { throw "Not a native x64 PE: $runtime." }
  $import=& ($dump.FullName) /NOLOGO /IMPORTS $bin
  if ($LASTEXITCODE -ne 0 -or !$import) { throw "Unable to inspect $runtime imports." }
  $found=@($import | Select-String -Pattern '(?i)(?:(?:msvcp|vcruntime|concrt|vcomp|msvcr|vcamp|vccorlib)\d+[a-z0-9_]*\.dll|api-ms-win-crt-[a-z0-9_-]+\.dll|ucrtbased\.dll)' -AllMatches)
  if ($found.Count -ne 0) { $found | Write-Host; throw "Dynamic Microsoft runtime imported by $runtime." }
  Write-Host "PASS $runtime inspected: no dynamic Microsoft VC runtime in normal or delay imports."
}
$stage=Join-Path $work 'stage'
$extract=Join-Path $work 'extracted'
$packet=Join-Path $work 'download'
$short=$pin.Substring(0,7)
$leaf="VoxGleam-Windows-x64-$short-input-consent-listening-QA.zip"
$zip=Join-Path $packet $leaf
$licenses=Join-Path $stage 'licenses'
New-Item -ItemType Directory -Path $stage,$extract,$packet,$licenses | Out-Null
foreach ($name in @('VoxGleam.exe','ebur128.dll')) {
  Copy-Item -LiteralPath (Join-Path $native $name) -Destination $stage
}
Copy-Item -LiteralPath (Join-Path $src 'LICENSE') -Destination (Join-Path $licenses 'VoxGleam-MIT.txt')
Copy-Item -LiteralPath (Join-Path $src 'docs/third-party.md') -Destination $licenses
Copy-Item -LiteralPath (Join-Path $j 'LICENSE.md') -Destination (Join-Path $licenses 'JUCE-LICENSE.md')
Copy-Item -LiteralPath (Join-Path $e 'COPYING') -Destination (Join-Path $licenses 'libebur128-COPYING.txt')
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip
Expand-Archive -LiteralPath $zip -DestinationPath $extract
if (@(Get-ChildItem -LiteralPath $extract -Force).Count -ne 3 -or
    !(Test-Path -LiteralPath (Join-Path $extract 'licenses') -PathType Container)) {
  throw 'Extracted portable contents did not match.'
}
foreach ($name in @('VoxGleam.exe','ebur128.dll')) {
  $from=Get-FileHash -LiteralPath (Join-Path $native $name) -Algorithm SHA256
  $to=Get-FileHash -LiteralPath (Join-Path $extract $name) -Algorithm SHA256
  if ($from.Hash -ne $to.Hash) { throw "ZIP extraction changed $name." }
  Write-Host "SHA256 $name $($from.Hash)"
}
if (@(Get-Process -Name VoxGleam -ErrorAction SilentlyContinue).Count -ne 0) { throw 'Expected a fresh CI session; will not attach.' }
$owned=Start-Process -FilePath (Join-Path $extract 'VoxGleam.exe') -WorkingDirectory $extract -PassThru
try {
  for ($k=0; $k -lt 120; $k++) {
    Start-Sleep -Milliseconds 250
    $owned.Refresh()
    if ($owned.HasExited) { throw "Native app exited before its idle window (code $($owned.ExitCode))" }
    if ($owned.MainWindowHandle -ne [IntPtr]::Zero -and $owned.MainWindowTitle -match 'VoxGleam') { break }
  }
  if ($owned.MainWindowHandle -eq [IntPtr]::Zero -or $owned.MainWindowTitle -notmatch 'VoxGleam') { throw 'Idle desktop window not found' }
  Write-Host 'PASS genuine native Windows desktop window, launched from isolated ZIP extraction.'
  if (!$owned.CloseMainWindow() -or !$owned.WaitForExit(15000)) { throw 'Idle desktop did not close cleanly.' }
  if ($owned.ExitCode -ne 0) { throw "Idle desktop returned $($owned.ExitCode)" }
  Write-Host 'PASS idle desktop closed without opening an audio file, device or permissions.'
} finally {
  if (!$owned.HasExited) { Stop-Process -Id $owned.Id -Force }
  $owned.Dispose()
}
$zipHash=(Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath (Join-Path $packet 'SHA256SUMS.txt') -Value "$zipHash  $leaf" -Encoding ascii
$notice=@'
# VoxGleam · 声择 Windows x64 输入权限与盲听联合验收版
此版本开放分析、A/B/C/D 切换及「定位差异」，并开放「机架 → 音频设备 → 录音输入预览」。Windows 10/11 上点击「刷新麦克风」、明确选中一行，再点「向 Windows 请求麦克风权限」。只观察本程序的 Windows 麦克风许可及同一对象复查，不代表选中设备已经开启，不能录音，也不会上传音频。请不要为试装关闭 Windows 的安全保护。
试听：在分析页载入干声、生成试听，手选 Windows 输出并切换两个匿名字母。点「定位差异」不会开始播放；没有集中的差异段会保持原位。
若不想测试麦克风权限，只测文件播放即可。首次允许、拒绝、撤销、换设备及耳机实听均未在用户真机验证。
解压 GitHub Actions 外层 ZIP 后，完整解包里面的便携 ZIP。在 Windows x64 图形桌面打开 VoxGleam.exe；ebur128.dll 必须留在同目录。无需安装器，不覆盖旧版。在 PowerShell 使用 Get-FileHash，核对附带的 SHA256SUMS.txt。
此包未签名，不是正式发布。若系统安全提示阻止运行，保留报错，不全局关闭 Defender 或 SmartScreen。未验用户机器、实体音频设备、第三方宿主或 Server Core。
'@
$notice+=[Environment]::NewLine+"VoxGleam 源码 $pin（tree $tree）：https://github.com/coder-zhuzm/VoxGleam/tree/$pin"
$notice+=[Environment]::NewLine+"固定 Windows 构建配方 $recipeSha：https://github.com/coder-zhuzm/VoxGleam/tree/$recipeSha/scripts"
$notice+=[Environment]::NewLine+'JUCE 固定源码：https://github.com/juce-framework/JUCE/tree/d6181bde38d858c283c3b7bf699ce6340c050b5d'
$notice+=[Environment]::NewLine+'libebur128 固定源码：https://github.com/jiixyj/libebur128/tree/67b33abe1558160ed76ada1322329b0e9e058b02'
$notice+=[Environment]::NewLine+'许可证保存在内层 ZIP 的 licenses/。此包执行原生 CTest、合成 CLI 盲听以及解压后空白工作台启动/关闭。'
Set-Content -LiteralPath (Join-Path $packet 'TRYOUT.zh-CN.md') -Value $notice -Encoding utf8
$expected=@($leaf,'TRYOUT.zh-CN.md','SHA256SUMS.txt') | Sort-Object
$actual=@(Get-ChildItem -LiteralPath $packet -Force)
if (@($actual | Where-Object PSIsContainer).Count -ne 0 -or
    @((Compare-Object $expected @($actual.Name | Sort-Object))).Count -ne 0) {
  throw 'Only the validated portable ZIP and two documentation files may enter artifact staging.'
}
Write-Host "PORTABLE_TEST_SHA256 $zipHash $leaf"
