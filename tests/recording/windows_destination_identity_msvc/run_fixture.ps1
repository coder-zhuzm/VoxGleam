param([Parameter(Mandatory=$true)][string]$Fixture)
$ErrorActionPreference = 'Stop'
$root = Join-Path ([System.IO.Path]::GetTempPath()) ('voxgleam-ntfs-id-' + [Guid]::NewGuid())
New-Item -ItemType Directory -Path $root | Out-Null
$junction = Join-Path $root 'alias'
try {
    $target = Join-Path $root 'selected'
    New-Item -ItemType Directory -Path $target, (Join-Path $root 'sibling') | Out-Null
    New-Item -ItemType File -Path (Join-Path $root 'file.txt') | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $target 'nested'), (Join-Path $root 'move-parent\leaf') | Out-Null
    New-Item -ItemType Junction -Path $junction -Target $target | Out-Null
    & $Fixture $root
    $testExit = $LASTEXITCODE
} finally {
    if (Test-Path -LiteralPath $junction) {
        # Remove the single generated junction, not its target.
        [System.IO.Directory]::Delete($junction)
    }
    Remove-Item -LiteralPath $root -Recurse -Force
}
exit $testExit
