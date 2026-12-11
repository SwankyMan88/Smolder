# Build SmolderSetup.exe: compile the setup program, then pack Smolder's
# files onto its end. Run it through build_setup.bat.
#
# The packed files go after the program: for each one a 2-byte name
# length, the name (UTF-8), an 8-byte size and the bytes; then the
# 8-byte offset of the first file and the 8 bytes "SMDPAK01".

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$root = Split-Path $here
$stub = Join-Path $env:TEMP 'smolder_setup_stub.exe'
$res = Join-Path $env:TEMP 'smolder_setup_res.o'
$out = Join-Path $root 'SmolderSetup.exe'

Push-Location $here
try {
    & windres setup.rc -O coff -o $res
    if ($LASTEXITCODE -ne 0) { throw "windres failed" }
    & g++ -std=c++20 -O2 -Wall -static -municode -mwindows -o $stub setup.cpp $res `
        -lcomctl32 -lshell32 -lole32 -ladvapi32
    if ($LASTEXITCODE -ne 0) { throw "g++ failed" }
} finally {
    Pop-Location
}

# The extension, freshly packaged.
& (Join-Path $root 'vscode-smolder\install.ps1') -PackageOnly | Out-Null
$vsix = Get-ChildItem (Join-Path $root 'vscode-smolder') -Filter *.vsix |
        Sort-Object LastWriteTime | Select-Object -Last 1

# What gets installed: published name -> file here.
$files = [ordered]@{}
$files['smolder.exe'] = Join-Path $root 'smolder.exe'
$files['smolder.ico'] = Join-Path $root 'windows\smolder.ico'
foreach ($doc in 'README.md', 'SYNTAX.md', 'DESIGN.md') { $files[$doc] = Join-Path $root $doc }
Get-ChildItem (Join-Path $root 'lib') -File | Where-Object { $_.Name -ne 'ffi_test.dll' } |
    ForEach-Object { $files["lib/$($_.Name)"] = $_.FullName }
Get-ChildItem (Join-Path $root 'examples') -File -Filter *.smd |
    ForEach-Object { $files["examples/$($_.Name)"] = $_.FullName }
Get-ChildItem (Join-Path $root 'examples\lib') -File -Filter *.smd |
    ForEach-Object { $files["examples/lib/$($_.Name)"] = $_.FullName }
$files['vscode/smolder.vsix'] = $vsix.FullName

$fs = [System.IO.File]::Create($out)
$w = New-Object System.IO.BinaryWriter($fs)
try {
    $w.Write([System.IO.File]::ReadAllBytes($stub))
    $start = [uint64]$fs.Position
    foreach ($name in $files.Keys) {
        $bytes = [System.IO.File]::ReadAllBytes($files[$name])
        $nb = [System.Text.Encoding]::UTF8.GetBytes($name)
        $w.Write([uint16]$nb.Length)
        $w.Write($nb)
        $w.Write([uint64]$bytes.Length)
        $w.Write($bytes)
    }
    $w.Write($start)
    $w.Write([System.Text.Encoding]::ASCII.GetBytes('SMDPAK01'))
} finally {
    $w.Close()
}
Remove-Item $stub, $res -ErrorAction SilentlyContinue
"built $out ($([math]::Round((Get-Item $out).Length / 1MB, 1)) MB, $($files.Count) files)"
