param([Parameter(Mandatory=$true)][string]$Fixture)
$ErrorActionPreference = 'Stop'
$root = Join-Path ([System.IO.Path]::GetTempPath()) ('voxgleam-ntfs-id-' + [Guid]::NewGuid())
New-Item -ItemType Directory -Path $root | Out-Null
$junction = Join-Path $root 'alias'
$childJunction = Join-Path $root 'dedicated-link\other'
try {
    $target = Join-Path $root 'selected'
    New-Item -ItemType Directory -Path $target, (Join-Path $root 'sibling') | Out-Null
    New-Item -ItemType File -Path (Join-Path $root 'file.txt') | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $target 'nested'), (Join-Path $root 'move-parent\leaf') | Out-Null
    New-Item -ItemType Junction -Path $junction -Target $target | Out-Null
    $writeDenied = Join-Path $root 'acl-denied'
    New-Item -ItemType Directory -Path $writeDenied | Out-Null
    $acl = [System.IO.Directory]::GetAccessControl($writeDenied)
    $who = [System.Security.Principal.WindowsIdentity]::GetCurrent().User
    $deny = [System.Security.AccessControl.FileSystemAccessRule]::new(
        $who, [System.Security.AccessControl.FileSystemRights]::CreateFiles, 'Deny')
    $acl.AddAccessRule($deny)
    [System.IO.Directory]::SetAccessControl($writeDenied, $acl)
    New-Item -ItemType Directory -Path (Join-Path $root 'dedicated-empty'),
        (Join-Path $root 'dedicated-hidden'), (Join-Path $root 'dedicated-link') | Out-Null
    $hiddenFile = Join-Path $root 'dedicated-hidden\hidden.txt'
    New-Item -ItemType File -Path $hiddenFile | Out-Null
    [System.IO.File]::SetAttributes($hiddenFile, [System.IO.FileAttributes]::Hidden)
    New-Item -ItemType Junction -Path $childJunction -Target $target | Out-Null
    & $Fixture $root
    $testExit = $LASTEXITCODE
} finally {
    if (Test-Path -LiteralPath $junction) {
        # Remove the single generated junction, not its target.
        [System.IO.Directory]::Delete($junction)
    }
    if (Test-Path -LiteralPath $childJunction) {
        [System.IO.Directory]::Delete($childJunction)
    }
    Remove-Item -LiteralPath $root -Recurse -Force
}
exit $testExit
