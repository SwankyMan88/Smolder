# Build SmolderSpeed.zip: the Smolder Speed download.
#
# Smolder comes in two downloads:
#   Lite   SmolderSetup.exe (installer\build_setup.bat): Smolder's own
#          code generator. Small, and builds in about half a second.
#   Speed  SmolderSpeed.zip (this script): the same, plus an llvm folder
#          with LLVM's clang, lld-link and llvm-dlltool, so that
#          'smolder --speed game.smd' makes the fastest programs.
#
# LLVM comes from its official GitHub release, unpacked into
# %LOCALAPPDATA%\smolder-llvm\llvm (see the README). Run build.bat first.

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$llvm = Join-Path $env:LOCALAPPDATA 'smolder-llvm\llvm'
$stage = Join-Path $env:TEMP 'SmolderSpeed'
$out = Join-Path $root 'SmolderSpeed.zip'

foreach ($tool in 'clang.exe', 'lld-link.exe', 'llvm-dlltool.exe') {
    if (-not (Test-Path (Join-Path $llvm "bin\$tool"))) { throw "missing $llvm\bin\$tool" }
}

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force "$stage\llvm\bin", "$stage\llvm\lib", "$stage\lib", "$stage\examples\lib" | Out-Null

Copy-Item (Join-Path $root 'smolder.exe') $stage
foreach ($doc in 'README.md', 'SYNTAX.md', 'DESIGN.md', 'LICENSE') { Copy-Item (Join-Path $root $doc) $stage }
Get-ChildItem (Join-Path $root 'lib') -File | Where-Object { $_.Name -ne 'ffi_test.dll' } | Copy-Item -Destination "$stage\lib"
Copy-Item (Join-Path $root 'examples\*.smd') "$stage\examples"
Copy-Item (Join-Path $root 'examples\lib\*.smd') "$stage\examples\lib"
foreach ($tool in 'clang.exe', 'lld-link.exe', 'llvm-dlltool.exe') { Copy-Item (Join-Path $llvm "bin\$tool") "$stage\llvm\bin" }
Copy-Item (Join-Path $llvm 'LICENSE.TXT') "$stage\llvm\LICENSE.TXT"

# kernel32.lib, so the speed build never has to make it.
$def = Join-Path $stage 'kernel32.def'
"LIBRARY KERNEL32.dll`nEXPORTS`nGetStdHandle`nWriteFile`nExitProcess`nGetProcessHeap`nHeapAlloc`nHeapReAlloc`nHeapFree" |
    Set-Content $def -Encoding ascii
& "$stage\llvm\bin\llvm-dlltool.exe" -m i386:x86-64 -d $def -l "$stage\llvm\lib\kernel32.lib"
if ($LASTEXITCODE -ne 0) { throw "llvm-dlltool failed" }
Remove-Item $def

if (Test-Path $out) { Remove-Item $out }
Compress-Archive -Path "$stage\*" -DestinationPath $out -CompressionLevel Optimal
$size = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum
"built $out ({0:N0} MB, {1:N0} MB unpacked)" -f ((Get-Item $out).Length / 1MB), ($size / 1MB)
