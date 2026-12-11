# Teach Windows about .smd files, for the current user only (no admin):
# the Smolder icon, the name "Smolder source file", and double-click opens
# the file in VS Code. Undo with unregister.bat.
#
# IconDir: where to keep a copy of the icon (the installer passes the
# install folder).

param([string]$IconDir = (Join-Path $env:LOCALAPPDATA 'Programs\Smolder'))

$ErrorActionPreference = 'Stop'

# Keep a copy of the icon in a fixed place, so moving the project
# folder does not break it.
$home_dir = $IconDir
New-Item -ItemType Directory -Force $home_dir | Out-Null
$ico = Join-Path $home_dir 'smolder.ico'
Copy-Item (Join-Path $PSScriptRoot 'smolder.ico') $ico -Force

# Find VS Code.
$exe = Join-Path $env:LOCALAPPDATA 'Programs\Microsoft VS Code\Code.exe'
$cmd = Get-Command code -ErrorAction SilentlyContinue
if ($cmd) {
    $guess = Join-Path (Split-Path (Split-Path $cmd.Source)) 'Code.exe'
    if (Test-Path $guess) { $exe = $guess }
}

$classes = 'HKCU:\Software\Classes'

function Set-Key($path, $value) {
    if (-not (Test-Path $path)) { New-Item $path -Force | Out-Null }
    Set-Item $path -Value $value
}

Set-Key "$classes\.smd" 'Smolder.Source'
Set-ItemProperty "$classes\.smd" 'Content Type' 'text/plain'
Set-ItemProperty "$classes\.smd" 'PerceivedType' 'text'

Set-Key "$classes\Smolder.Source" 'Smolder source file'
Set-Key "$classes\Smolder.Source\DefaultIcon" $ico
if (Test-Path $exe) {
    Set-Key "$classes\Smolder.Source\shell\open\command" "`"$exe`" `"%1`""
} else {
    Write-Host "VS Code not found; .smd files get the icon but no double-click action."
}

# Tell Explorer to redraw file icons.
Add-Type -Namespace Win32 -Name Shell -MemberDefinition @'
[DllImport("shell32.dll")]
public static extern void SHChangeNotify(int eventId, int flags, System.IntPtr a, System.IntPtr b);
'@
[Win32.Shell]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)

Write-Host "Registered .smd files (icon: $ico)"
