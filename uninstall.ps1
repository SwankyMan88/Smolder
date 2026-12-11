# Remove what install.ps1 added. Run it through uninstall.bat.
# Your own .smd files are never touched.

$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
$dest = Join-Path $env:LOCALAPPDATA 'Programs\Smolder'

# VS Code extension
if (Get-Command code -ErrorAction SilentlyContinue) {
    & code --uninstall-extension smolder-lang.smolder 2>&1 | Where-Object { $_ -notmatch 'Deprecation|trace-deprecation' }
}

# .smd files
& "$src\windows\unregister.ps1" -IconDir $dest

# PATH
$path = [Environment]::GetEnvironmentVariable('Path', 'User')
if ($path) {
    $parts = $path.Split(';') | Where-Object { $_ -ne '' -and $_.TrimEnd('\') -ine $dest }
    [Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User')
    Write-Host "Removed $dest from your PATH"
}

# Files: only the install folder, and only if it is Smolder's.
if ((Test-Path "$dest\smolder.exe") -or (Test-Path "$dest\lib\raylib.smd")) {
    Remove-Item $dest -Recurse -Force
    Write-Host "Removed $dest"
}

Write-Host "Smolder is uninstalled."
