# Public entry and private Windows resource and packaging steps.
param(
    [switch]$SkipBuild,
    [switch]$NoBump, # Compatibility: all builds now leave package.blood unchanged.
    [switch]$PortableOnly,
    [switch]$BuildOnly,
    [switch]$GrpcOnly,
    [string]$GrpcTargetPath,
    [string]$StageDir,
    [string]$StageMode,
    [string]$StageVersion,
    [string]$StageId
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
function Find-Blood {
    $cmd = Get-Command blood -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $fallback = Join-Path $env:LOCALAPPDATA 'Programs\Blood\bin\blood.exe'
    if (Test-Path $fallback) { return $fallback }
    throw 'blood.exe not found. Install Blood 0.0.26 or put blood on PATH.'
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

if (!$StageDir) {
    if ($GrpcTargetPath) {
        throw 'In-place injection into an unverified EXE is unavailable. Use -BuildOnly and copy the complete EXE.'
    }
    if ($GrpcOnly) {
        Write-Warning '-GrpcOnly now builds the complete executable with its matching helper.'
        $BuildOnly = $true
    }
    if ($BuildOnly -and $PortableOnly) { throw 'Choose -BuildOnly or -PortableOnly.' }
    $options = @('build')
    if ($PortableOnly) { $options += '--archive' }
    elseif (!$BuildOnly) { $options += '--installer' }
    if ($SkipBuild) { $options += '--skip-build' }
    $previousPath = $env:PATH
    try {
        $blood = Find-Blood
        $env:PATH = (Split-Path -Parent $blood) + ';' + $previousPath
        & py -3 (Join-Path $root 'scripts\build.py') @options
        if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE." }
    } finally {
        $env:PATH = $previousPath
    }
    return
}

$buildDir = (Resolve-Path -LiteralPath $StageDir).Path
$work = Split-Path -Parent $buildDir
if ((Split-Path -Leaf $buildDir) -ne 'files' -or (Split-Path -Leaf $work) -notlike '.stage-*' -or
    (Split-Path -Parent $work) -ne (Join-Path $root 'build') -or
    $StageVersion -notmatch '^\d+\.\d+\.\d+$' -or
    $StageId -notmatch ('^' + [regex]::Escape($StageVersion) + '-[A-F0-9]{16}$')) {
    throw 'Expected a private staging directory and a build identifier from scripts/build.py.'
}
$exePath = Join-Path $buildDir 'cliptools.exe'
if ($StageMode -eq 'archive') {
    & (Join-Path $PSScriptRoot 'package-portable.ps1') -Version $StageVersion -BloodPath (Find-Blood) -BuildDir $buildDir
    return
}
if ($StageMode -eq 'installer') {
    $iscc = Find-Iscc
    $issPath = Join-Path $PSScriptRoot 'cliptools.iss'
    & $iscc "/DAppVersion=$StageVersion" "/DAppVersionQuad=$StageVersion.0" "/DStageDir=$buildDir" $issPath
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed with exit code $LASTEXITCODE." }
    return
}
if ($StageMode -ne 'inject') { throw 'Invalid Windows packaging step.' }
$icoPath = Join-Path $root 'platform\win\cliptools.ico'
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
                    if (off + 16 > b.Length) throw new Exception("icon directory is truncated");
                    byte width = b[off], height = b[off + 1], colors = b[off + 2], reserved = b[off + 3];
                    ushort planes = BitConverter.ToUInt16(b, off + 4);
                    ushort bpp = BitConverter.ToUInt16(b, off + 6);
                    uint size = BitConverter.ToUInt32(b, off + 8);
                    uint pos = BitConverter.ToUInt32(b, off + 12);
                    if ((long)pos + size > b.Length) throw new Exception("icon image is truncated");
                    byte[] img = new byte[size];
                    Array.Copy(b, pos, img, 0, (int)size);
                    int id = i + 1;
                    if (!UpdateResourceW(h, ResId(3), ResId(id), 0, img, size))
                        throw new Exception("UpdateResource RT_ICON failed: " + Marshal.GetLastWin32Error());
                    w.Write(width); w.Write(height); w.Write(colors); w.Write(reserved);
                    w.Write(planes); w.Write(bpp); w.Write(size); w.Write((ushort)id);
                }
                w.Flush();
                byte[] group = ms.ToArray();
                if (!UpdateResourceW(h, ResId(14), ResId(1), 0, group, (uint)group.Length))
                    throw new Exception("UpdateResource RT_GROUP_ICON failed: " + Marshal.GetLastWin32Error());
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

$grpcResult = [CliptoolsIconResource]::InjectResources($exePath, $buildDir, @('cliptools-grpc.exe', 'grpc-notices.txt'), 104)
if ($grpcResult -ne 'ok') { throw "gRPC resource injection failed: $grpcResult" }
$buildId = $StageId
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
