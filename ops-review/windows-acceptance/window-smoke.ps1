param(
    [Parameter(Mandatory=$true)][string]$Desktop,
    [Parameter(Mandatory=$true)][string]$Meter
)
$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT -or ![Environment]::Is64BitProcess) { throw "Windows x64 needed" }
if (@(Get-Process -Name 'VoxGleam' -ErrorAction SilentlyContinue).Count -ne 0) { throw 'Use a clean, isolated Windows test session.' }
$exe = (Resolve-Path -LiteralPath $Desktop).Path
if ((Split-Path $exe -Leaf) -cne 'VoxGleam.exe') { throw 'Unexpected desktop' }
$dir = Split-Path $exe -Parent
if ((Resolve-Path -LiteralPath $Meter).Path -ne (Join-Path $dir 'ebur128.dll')) { throw 'Unexpected meter' }
# Empty workspace; no user files, audio route or hardware test.
$p = Start-Process -FilePath $exe -WorkingDirectory $dir -PassThru
try {
    $seen = $false
    for ($i=0; $i -lt 100; $i++) {
        Start-Sleep -Milliseconds 250
        $p.Refresh()
        if ($p.HasExited) { throw "Desktop exited before window: $($p.ExitCode)" }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero -and $p.MainWindowTitle -match 'VoxGleam' -and $p.Responding) {
            $seen = $true
            break
        }
    }
    if (!$seen) { throw 'No responding VoxGleam window on this test session' }
    Start-Sleep -Milliseconds 1200
    $p.Refresh()
    if ($p.HasExited -or !$p.Responding -or !$p.CloseMainWindow() -or !$p.WaitForExit(10000) -or $p.ExitCode -ne 0) {
        throw 'Extracted desktop did not close normally'
    }
    Write-Host 'PASS extracted native VoxGleam.exe: main window responded, closed, exit 0. No audio devices tested.'
} finally {
    if (!$p.HasExited) { $p.Kill() }
    $p.Dispose()
}
