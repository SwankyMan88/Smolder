# Undo register.ps1: remove the .smd file type and the icon copy.

param([string]$IconDir = (Join-Path $env:LOCALAPPDATA 'Programs\Smolder'))

$ErrorActionPreference = 'Stop'
$classes = 'HKCU:\Software\Classes'

if ((Test-Path "$classes\.smd") -and ((Get-Item "$classes\.smd").GetValue('') -eq 'Smolder.Source')) {
    Remove-Item "$classes\.smd" -Recurse
}
if (Test-Path "$classes\Smolder.Source") { Remove-Item "$classes\Smolder.Source" -Recurse }

# The icon copy, here and where older versions kept it.
foreach ($dir in @($IconDir, (Join-Path $env:LOCALAPPDATA 'Smolder'))) {
    if (Test-Path "$dir\smolder.ico") { Remove-Item "$dir\smolder.ico" }
    if ((Test-Path $dir) -and -not (Get-ChildItem $dir)) { Remove-Item $dir }
}

Add-Type -Namespace Win32 -Name Shell -MemberDefinition @'
[DllImport("shell32.dll")]
public static extern void SHChangeNotify(int eventId, int flags, System.IntPtr a, System.IntPtr b);
'@
[Win32.Shell]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)

Write-Host "Removed the .smd file type"
