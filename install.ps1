# Install Smolder for this Windows user. No admin rights or internet
# needed. Run it through install.bat. Undo with uninstall.bat.
#
#   - copies smolder.exe, the libraries (raylib), the examples and the
#     docs to %LOCALAPPDATA%\Programs\Smolder
#   - adds that folder to your PATH, so 'smolder run game.smd' works in
#     any folder (in terminals opened after installing)
#   - gives .smd files the Smolder icon, opening them in VS Code
#   - installs the VS Code extension (colors, Run, Build, Profile)

$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
$dest = Join-Path $env:LOCALAPPDATA 'Programs\Smolder'

# The compiler: in the download, or built here if g++ is around.
if (-not (Test-Path "$src\smolder.exe")) {
    if (Get-Command g++ -ErrorAction SilentlyContinue) {
        Write-Host "Building smolder.exe..."
        & cmd /c "`"$src\build.bat`""
    }
    if (-not (Test-Path "$src\smolder.exe")) { throw "smolder.exe is missing from $src" }
}

# Files
Write-Host "Copying Smolder to $dest"
foreach ($dir in @($dest, "$dest\lib", "$dest\examples", "$dest\examples\lib")) {
    New-Item -ItemType Directory -Force $dir | Out-Null
}
Copy-Item "$src\smolder.exe" $dest -Force
Get-ChildItem "$src\lib" -File | Where-Object { $_.Name -ne 'ffi_test.dll' } |
    Copy-Item -Destination "$dest\lib" -Force
Get-ChildItem "$src\examples" -File -Filter *.smd | Copy-Item -Destination "$dest\examples" -Force
Get-ChildItem "$src\examples\lib" -File -Filter *.smd | Copy-Item -Destination "$dest\examples\lib" -Force
foreach ($doc in 'SYNTAX.md', 'DESIGN.md') {
    if (Test-Path "$src\$doc") { Copy-Item "$src\$doc" $dest -Force }
}
Copy-Item "$src\windows\smolder.ico" $dest -Force

# PATH (for this user only)
$path = [Environment]::GetEnvironmentVariable('Path', 'User')
$parts = @()
if ($path) { $parts = $path.Split(';') | Where-Object { $_ -ne '' } }
if (-not ($parts | Where-Object { $_.TrimEnd('\') -ieq $dest })) {
    [Environment]::SetEnvironmentVariable('Path', (($parts + $dest) -join ';'), 'User')
    Write-Host "Added $dest to your PATH"
} else {
    Write-Host "$dest is already on your PATH"
}

# .smd files
& "$src\windows\register.ps1" -IconDir $dest

# VS Code extension
if (Get-Command code -ErrorAction SilentlyContinue) {
    & "$src\vscode-smolder\install.ps1"
} else {
    Write-Host "VS Code's 'code' command was not found; skipping the extension."
}

Write-Host ""
Write-Host "Smolder is installed. Open a new terminal (and restart VS Code) and try:"
Write-Host "    smolder run `"$dest\examples\hello.smd`""
