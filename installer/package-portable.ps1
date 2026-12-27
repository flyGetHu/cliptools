# Archive the same resource-injected executable that was archived with the PDB.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$BloodPath,
    [Parameter(Mandatory = $true)][string]$BuildDir
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$work = Split-Path -Parent $build
if ((Split-Path -Leaf $build) -ne 'files' -or (Split-Path -Leaf $work) -notlike '.stage-*' -or
    (Split-Path -Parent $work) -ne (Join-Path $root 'build')) {
    throw 'Run package.cmd -PortableOnly to build in an isolated directory.'
}
$bloodRoot = Split-Path -Parent (Split-Path -Parent $BloodPath)
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid package version.' }
$files = [ordered]@{
    'cliptools.exe' = Join-Path $build 'cliptools.exe'
    'Quickstart.md' = Join-Path $PSScriptRoot 'Quickstart.md'
    'notices/grpc.txt' = Join-Path $build 'grpc-notices.txt'
    'notices/JetBrainsMono-OFL.txt' = Join-Path $root 'platform\win\fonts\JetBrainsMono-OFL.txt'
    'notices/Blood/LICENSE' = Join-Path $bloodRoot 'LICENSE'
    'notices/Blood/THIRD-PARTY-NOTICES.md' = Join-Path $bloodRoot 'THIRD-PARTY-NOTICES.md'
    'notices/Blood/UNICODE-LICENSE.txt' = Join-Path $bloodRoot 'UNICODE-LICENSE.txt'
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = Join-Path $build "cliptools-$Version-windows-x64.zip"
$temp = Join-Path $build ([IO.Path]::GetRandomFileName())
try {
    $archive = [IO.Compression.ZipFile]::Open($temp, 'Create')
    try {
        foreach ($item in $files.GetEnumerator()) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $item.Value, $item.Key)
        }
    } finally {
        $archive.Dispose()
    }
    Move-Item -LiteralPath $temp -Destination $zip -Force
} finally {
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
}
