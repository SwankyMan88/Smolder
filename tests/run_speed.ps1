# Run every test with the speed build (smolder --speed) and check its
# output against the same .out files the lite build uses.
#     powershell -File tests\run_speed.ps1
Set-Location (Split-Path $PSScriptRoot)
$tmp = Join-Path $env:TEMP 'smolder_speed_tests'
New-Item -ItemType Directory -Force $tmp | Out-Null
$pass = 0; $fail = 0
foreach ($f in Get-ChildItem tests\*.smd) {
    $out = [IO.Path]::ChangeExtension($f.FullName, '.out')
    if (-not (Test-Path $out)) { continue }
    $msg = & .\smolder.exe --speed $f.FullName -o "$tmp\t.exe" 2>&1
    if ($LASTEXITCODE -ne 0) {
        "FAIL $($f.Name): does not build: " + ($msg | Out-String).Trim()
        $fail++
        continue
    }
    $in = [IO.Path]::ChangeExtension($f.FullName, '.in')
    $redir = if (Test-Path $in) { "< `"$in`"" } else { '< nul' }
    cmd /v:on /c "`"$tmp\t.exe`" $redir > `"$tmp\t.txt`" 2>nul & echo exit !errorlevel!>> `"$tmp\t.txt`""
    fc.exe /b "$tmp\t.txt" $out > $null
    if ($LASTEXITCODE -eq 0) { $pass++ } else { "FAIL $($f.Name): output differs"; $fail++ }
}
"speed build: $pass passed, $fail failed"
