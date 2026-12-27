# Use the native x64 SDK environment for the compiler, fixture executables and linker.
$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x64 tools not found' }
Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vs -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
foreach ($key in 'INCLUDE','LIB','LIBPATH','WindowsSdkDir','WindowsSDKVersion','VCToolsInstallDir') {
    $value = [Environment]::GetEnvironmentVariable($key)
    if (!$value) { throw "Missing $key" }
    "$key=$value" >> $env:GITHUB_ENV
}
$llvm = Join-Path $env:ProgramFiles 'LLVM\bin'
foreach ($name in 'clang.exe','lld-link.exe','LLVM-C.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $llvm $name))) { throw "Missing $name" }
}
"BLOOD_CC=$llvm\clang.exe" >> $env:GITHUB_ENV
"BLOOD_LLVM_DLL=$llvm\LLVM-C.dll" >> $env:GITHUB_ENV
$llvm >> $env:GITHUB_PATH
(Join-Path $env:VCToolsInstallDir 'bin\Hostx64\x64') >> $env:GITHUB_PATH
(Join-Path $env:WindowsSdkDir "bin\$($env:WindowsSDKVersion.TrimEnd('\'))\x64") >> $env:GITHUB_PATH
