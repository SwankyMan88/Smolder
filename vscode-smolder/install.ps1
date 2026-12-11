# Package the Smolder extension as a .vsix and install it into VS Code.
# Works offline and without admin rights. Run it through install.bat.
# -PackageOnly: just make the .vsix (the setup program carries it).

param([switch]$PackageOnly)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$dir = $PSScriptRoot
$pkg = Get-Content (Join-Path $dir 'package.json') -Raw | ConvertFrom-Json
$out = Join-Path $dir "smolder-$($pkg.version).vsix"

# Files that go into the extension.
$files = @(
    'package.json',
    'extension.js',
    'language-configuration.json',
    'snippets.json',
    'syntaxes/smolder.tmLanguage.json',
    'icons/smolder.svg',
    'icons/smolder.png'
)

$manifest = @"
<?xml version="1.0" encoding="utf-8"?>
<PackageManifest Version="2.0.0" xmlns="http://schemas.microsoft.com/developer/vsx-schema/2011" xmlns:d="http://schemas.microsoft.com/developer/vsx-schema-design/2011">
  <Metadata>
    <Identity Language="en-US" Id="$($pkg.name)" Version="$($pkg.version)" Publisher="$($pkg.publisher)" />
    <DisplayName>$($pkg.displayName)</DisplayName>
    <Description xml:space="preserve">$($pkg.description)</Description>
    <Categories>Programming Languages</Categories>
    <Properties>
      <Property Id="Microsoft.VisualStudio.Code.Engine" Value="$($pkg.engines.vscode)" />
      <Property Id="Microsoft.VisualStudio.Code.ExtensionKind" Value="workspace" />
    </Properties>
  </Metadata>
  <Installation>
    <InstallationTarget Id="Microsoft.VisualStudio.Code" />
  </Installation>
  <Dependencies />
  <Assets>
    <Asset Type="Microsoft.VisualStudio.Code.Manifest" Path="extension/package.json" Addressable="true" />
    <Asset Type="Microsoft.VisualStudio.Services.Icons.Default" Path="extension/icons/smolder.png" Addressable="true" />
  </Assets>
</PackageManifest>
"@

$types = @"
<?xml version="1.0" encoding="utf-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
  <Default Extension=".json" ContentType="application/json" />
  <Default Extension=".js" ContentType="application/javascript" />
  <Default Extension=".vsixmanifest" ContentType="text/xml" />
  <Default Extension=".svg" ContentType="image/svg+xml" />
  <Default Extension=".png" ContentType="image/png" />
</Types>
"@

# A .vsix is a zip file. Entry names must use forward slashes.
function Add-Text($zip, $name, $text) {
    $entry = $zip.CreateEntry($name)
    $w = New-Object System.IO.StreamWriter($entry.Open(), (New-Object System.Text.UTF8Encoding($false)))
    $w.Write($text)
    $w.Close()
}

if (Test-Path $out) { Remove-Item $out }
$zip = [System.IO.Compression.ZipFile]::Open($out, 'Create')
try {
    Add-Text $zip 'extension.vsixmanifest' $manifest
    Add-Text $zip '[Content_Types].xml' $types
    foreach ($f in $files) {
        $src = Join-Path $dir ($f -replace '/', '\')
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $src, "extension/$f")
    }
} finally {
    $zip.Dispose()
}
Write-Host "packaged $out"
if ($PackageOnly) { return }

& code --install-extension $out --force
if ($LASTEXITCODE -ne 0) { throw "VS Code could not install the extension" }
Write-Host "Done. Reload VS Code (Ctrl+Shift+P, 'Reload Window') to use it."
