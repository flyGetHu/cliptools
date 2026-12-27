# Resolve the most recent local crash with the exact symbol archive from packaging.
param([string]$LogPath)
$ErrorActionPreference = 'Stop'
if (-not $LogPath) {
    $data = if ($env:CLIPTOOLS_DATA_DIR) { $env:CLIPTOOLS_DATA_DIR } else {
        Join-Path $env:APPDATA 'com.flygethu.cliptools'
    }
    $LogPath = Join-Path $data 'logs\crash.log'
}

$lines = @(Get-Content -LiteralPath $LogPath -Encoding ASCII -Tail 25)
$offsets = @()
$build = $null
foreach ($line in $lines) {
    if ($line -match ' event=(exception|abort) ') {
        $offsets = @()
        $build = $null
        if ($line -match ' build=(\d+\.\d+\.\d+(?:\.\d+)?-[A-F0-9]{16}) ') { $build = $Matches[1] }
    } elseif ($line -match '^  #(\d+) cliptools\.exe\+(0x[A-F0-9]{1,16})$') {
        $offsets += $Matches[2]
    }
}
if (!$lines.Count) { Write-Output 'No crash recorded.'; return }
if (!$build) { throw 'No packaged build identifier in the last crash.' }
if (!$offsets.Count) { throw 'No cliptools.exe frames in the last crash.' }
$folder = Join-Path $PSScriptRoot "..\build\symbols\$build"
$exe = Join-Path $folder 'cliptools.exe'
$pdb = Join-Path $folder 'cliptools.pdb'
if (!(Test-Path -LiteralPath $exe) -or !(Test-Path -LiteralPath $pdb)) {
    throw "Missing local symbol archive for $build."
}
$manifestPath = Join-Path $folder 'cliptools-build.json'
if (Test-Path -LiteralPath $manifestPath) {
    $manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($manifest.schema -ne 1 -or $manifest.build_id -ne $build -or
        (Get-FileHash -Algorithm SHA256 -LiteralPath $exe).Hash -ne $manifest.files.'cliptools.exe' -or
        (Get-FileHash -Algorithm SHA256 -LiteralPath $pdb).Hash -ne $manifest.files.'cliptools.pdb') {
        throw "Symbol archive does not match the build manifest for $build."
    }
    Write-Output "Source SHA-256 $($manifest.source.sha256)"
} else {
    Write-Warning 'Legacy symbol archive without a build manifest.'
}
$symbolizer = (Get-Command llvm-symbolizer.exe -CommandType Application).Source
Write-Output "Build $build"
& $symbolizer --relative-address "--obj=$exe" @offsets
if ($LASTEXITCODE -ne 0) { throw 'llvm-symbolizer failed.' }
