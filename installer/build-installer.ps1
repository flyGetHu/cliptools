# Builds build\cliptools.exe, injects platform\win\cliptools.ico and the bundled
# JetBrains Mono fonts and native gRPC client into PE resources, bumps the patch version in package.blood,
# then compiles the Inno Setup installer into build\. Pass -NoBump to keep the version.
param(
    [switch]$SkipBuild,
    [switch]$NoBump,
    [switch]$PortableOnly,
    [switch]$GrpcOnly,
    [string]$GrpcTargetPath
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root 'build'
$exePath = Join-Path $buildDir 'cliptools.exe'
$icoPath = Join-Path $root 'platform\win\cliptools.ico'
$issPath = Join-Path $PSScriptRoot 'cliptools.iss'
if ($GrpcTargetPath) {
    if (-not $GrpcOnly) { throw '-GrpcTargetPath requires -GrpcOnly.' }
    $exePath = (Resolve-Path -LiteralPath $GrpcTargetPath).Path
}

function Find-Blood {
    $cmd = Get-Command blood -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $fallback = Join-Path $env:LOCALAPPDATA 'Programs\Blood\bin\blood.exe'
    if (Test-Path $fallback) { return $fallback }
    throw 'blood.exe not found. Install Blood 0.0.21 or put blood on PATH.'
}

function Find-Iscc {
    $cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) { return $candidate }
    }
    throw 'ISCC.exe not found. Install Inno Setup 6 (winget install JRSoftware.InnoSetup).'
}

function Get-AppVersion {
    param([switch]$NoBump)
    $packagePath = Join-Path $root 'package.blood'
    $package = Get-Content $packagePath -Raw -Encoding UTF8
    if ($package -notmatch 'version:\s*"(\d+\.\d+\.\d+(?:\.\d+)?)"') {
        throw 'Could not find numeric version (x.y.z or x.y.z.w) in package.blood.'
    }
    $current = $Matches[1]
    $parts = $current.Split('.')
    $next = $current
    if (-not $NoBump) {
        if ($parts.Length -eq 3) {
            $parts[2] = [string]([int]$parts[2] + 1)
        } else {
            $parts[3] = [string]([int]$parts[3] + 1)
        }
        $next = $parts -join '.'
        $pattern = '(version:\s*")' + [regex]::Escape($current) + '(")'
        $match = [regex]::Match($package, $pattern)
        if (-not $match.Success) { throw 'Could not update version in package.blood.' }
        $updated = $package.Substring(0, $match.Index) + $match.Groups[1].Value + $next + $match.Groups[2].Value + $package.Substring($match.Index + $match.Length)
        [System.IO.File]::WriteAllText($packagePath, $updated, (New-Object System.Text.UTF8Encoding($false)))
        Write-Output "Version: $current -> $next"
    }
    $quad = if ($next.Split('.').Length -eq 3) { "$next.0" } else { $next }
    return @{ Version = $next; Quad = $quad; Previous = $current }
}

if (-not ('CliptoolsIconResource' -as [type])) {
    Add-Type @"
using System;
using System.IO;
using System.Runtime.InteropServices;

public class CliptoolsIconResource {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr BeginUpdateResourceW(string fileName, bool deleteExisting);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr type, IntPtr name, ushort lang, byte[] data, uint cbData);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EndUpdateResourceW(IntPtr hUpdate, bool discard);

    static IntPtr ResId(int id) { return new IntPtr(id); }

    public static string Inject(string exe, string ico, string buildId) {
        byte[] b = File.ReadAllBytes(ico);
        if (b.Length < 6) return "icon file is too short";
        int count = BitConverter.ToUInt16(b, 4);
        if (count < 1) return "icon file has no images";
        IntPtr h = BeginUpdateResourceW(exe, false);
        if (h == IntPtr.Zero) return "BeginUpdateResource failed: " + Marshal.GetLastWin32Error();
        try {
            byte[] buildBytes = System.Text.Encoding.ASCII.GetBytes(buildId);
            if (!UpdateResourceW(h, ResId(10), ResId(100), 0, buildBytes, (uint)buildBytes.Length))
                throw new Exception("UpdateResource build identifier failed: " + Marshal.GetLastWin32Error());
            using (MemoryStream ms = new MemoryStream()) {
                BinaryWriter w = new BinaryWriter(ms);
                w.Write((ushort)0);
                w.Write((ushort)1);
                w.Write((ushort)count);
                for (int i = 0; i < count; i++) {
                    int off = 6 + i * 16;
                    if (off + 16 > b.Length) return "icon directory is truncated";
                    byte width = b[off], height = b[off + 1], colors = b[off + 2], reserved = b[off + 3];
                    ushort planes = BitConverter.ToUInt16(b, off + 4);
                    ushort bpp = BitConverter.ToUInt16(b, off + 6);
                    uint size = BitConverter.ToUInt32(b, off + 8);
                    uint pos = BitConverter.ToUInt32(b, off + 12);
                    if ((long)pos + size > b.Length) return "icon image is truncated";
                    byte[] img = new byte[size];
                    Array.Copy(b, pos, img, 0, (int)size);
                    int id = i + 1;
                    if (!UpdateResourceW(h, ResId(3), ResId(id), 0, img, size))
                        return "UpdateResource RT_ICON failed: " + Marshal.GetLastWin32Error();
                    w.Write(width); w.Write(height); w.Write(colors); w.Write(reserved);
                    w.Write(planes); w.Write(bpp); w.Write(size); w.Write((ushort)id);
                }
                w.Flush();
                byte[] group = ms.ToArray();
                if (!UpdateResourceW(h, ResId(14), ResId(1), 0, group, (uint)group.Length))
                    return "UpdateResource RT_GROUP_ICON failed: " + Marshal.GetLastWin32Error();
            }
            if (!EndUpdateResourceW(h, false))
                return "EndUpdateResource failed: " + Marshal.GetLastWin32Error();
            return "ok";
        } catch (Exception e) {
            EndUpdateResourceW(h, true);
            return e.Message;
        }
    }

    public static string InjectResources(string exe, string sourceDir, string[] names, int firstId) {
        IntPtr h = BeginUpdateResourceW(exe, false);
        if (h == IntPtr.Zero) return "BeginUpdateResource failed: " + Marshal.GetLastWin32Error();
        try {
            for (int i = 0; i < names.Length; i++) {
                string path = Path.Combine(sourceDir, names[i]);
                if (!File.Exists(path)) throw new FileNotFoundException("missing bundled resource: " + names[i]);
                byte[] data = File.ReadAllBytes(path);
                if (!UpdateResourceW(h, ResId(10), ResId(firstId + i), 0, data, (uint)data.Length))
                    throw new Exception("UpdateResource RT_RCDATA " + names[i] + " failed: " + Marshal.GetLastWin32Error());
            }
            if (!EndUpdateResourceW(h, false))
                return "EndUpdateResource failed: " + Marshal.GetLastWin32Error();
            return "ok";
        } catch (Exception e) {
            EndUpdateResourceW(h, true);
            return e.Message;
        }
    }
}
"@
}

New-Item -ItemType Directory -Force -Path $buildDir | Out-Null
if (-not $GrpcOnly) { $version = Get-AppVersion -NoBump:$NoBump }

if (-not $SkipBuild -and -not $GrpcOnly) {
    $blood = Find-Blood
    Push-Location $root
    try {
        & $blood build cliptools.main --symbols -o $exePath
        if ($LASTEXITCODE -ne 0) { throw "blood build failed with exit code $LASTEXITCODE." }
    } finally {
        Pop-Location
    }
}

if (-not (Test-Path $exePath)) { throw "Missing $exePath" }
Push-Location (Join-Path $root 'platform\grpc')
try {
    $grpcName = 'cliptools-grpc.exe'
    $noticesName = 'grpc-notices.txt'
    & go build -mod=readonly -buildvcs=false -trimpath -ldflags '-s -w' -o (Join-Path $buildDir $grpcName) .
    if ($LASTEXITCODE -ne 0) { throw 'Failed to build gRPC client (requires Go 1.26 or newer).' }
    $goRoot = & go env GOROOT
    $modules = & go list -mod=readonly -deps -f '{{with .Module}}{{if not .Main}}{{.Path}} {{.Version}}|{{.Dir}}{{end}}{{end}}' .
    if ($LASTEXITCODE -ne 0) { throw 'Unable to list gRPC client dependencies.' }
    $notices = @('Go', [IO.File]::ReadAllText((Join-Path $goRoot 'LICENSE')))
    foreach ($module in ($modules | Sort-Object -Unique)) {
        $name, $moduleDir = $module.Split('|')
        $notices += $name
        $license = @('LICENSE', 'LICENSE.md', 'LICENCE') | ForEach-Object {
            Join-Path $moduleDir $_
        } | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
        if (-not $license) { throw "Missing license for $name" }
        $notices += [IO.File]::ReadAllText($license)
        foreach ($file in Get-ChildItem -LiteralPath $moduleDir -Filter 'NOTICE*' -File) {
            $notices += [IO.File]::ReadAllText($file.FullName)
        }
    }
    [IO.File]::WriteAllLines((Join-Path $buildDir $noticesName), [string[]]$notices)
} finally {
    Pop-Location
}
$grpcResult = [CliptoolsIconResource]::InjectResources($exePath, $buildDir, @($grpcName, $noticesName), 104)
if ($grpcResult -ne 'ok') { throw "gRPC resource injection failed: $grpcResult" }
if ($GrpcOnly) { return }

if (-not (Test-Path $icoPath)) { throw "Missing $icoPath" }

$sha = [System.Security.Cryptography.SHA256]::Create()
try {
    $hash = $sha.ComputeHash([System.IO.File]::ReadAllBytes($exePath))
    $fingerprint = [BitConverter]::ToString($hash, 0, 8).Replace('-', '')
} finally {
    $sha.Dispose()
}
$buildId = "$($version.Version)-$fingerprint"
$iconResult = [CliptoolsIconResource]::Inject($exePath, $icoPath, $buildId)
if ($iconResult -ne 'ok') {
    throw "Icon injection failed (close cliptools.exe if it is running): $iconResult"
}
$fontDir = Join-Path $root 'platform\win\fonts'
$fonts = @('JetBrainsMono-Regular.ttf', 'JetBrainsMono-Bold.ttf', 'JetBrainsMono-OFL.txt')
$fontResult = [CliptoolsIconResource]::InjectResources($exePath, $fontDir, $fonts, 101)
if ($fontResult -ne 'ok') {
    throw "Font injection failed (close cliptools.exe if it is running): $fontResult"
}

$bytes = [System.IO.File]::ReadAllBytes($exePath)
$pe = [BitConverter]::ToInt32($bytes, 0x3C)
$subsystem = [BitConverter]::ToUInt16($bytes, $pe + 24 + 68)
if ($subsystem -ne 2) {
    throw "Expected Windows GUI subsystem (2), got $subsystem."
}

# Keep the exact executable and PDB together for offline crash symbolication.
# The installer includes only the executable.
if (-not $SkipBuild) {
    $symbols = Join-Path $buildDir "symbols\$buildId"
    $pdb = [IO.Path]::ChangeExtension($exePath, '.pdb')
    New-Item -ItemType Directory -Path $symbols -Force | Out-Null
    Copy-Item -LiteralPath $exePath, $pdb -Destination $symbols
    Write-Output "Local symbols: $symbols"
}
if ($PortableOnly) {
    & (Join-Path $PSScriptRoot 'package-portable.ps1') -Version $version.Version -BloodPath (Find-Blood)
    return
}
$iscc = Find-Iscc
& $iscc "/DAppVersion=$($version.Version)" "/DAppVersionQuad=$($version.Quad)" $issPath
if ($LASTEXITCODE -ne 0) { throw "ISCC failed with exit code $LASTEXITCODE." }

$installer = Join-Path $buildDir "cliptools-$($version.Version)-setup.exe"
if (-not (Test-Path $installer)) { throw "Installer was not produced: $installer" }
$sizeMb = [Math]::Round((Get-Item $installer).Length / 1MB, 2)
Write-Output "Installer: $installer ($sizeMb MB) version $($version.Version)"
