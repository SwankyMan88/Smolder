# Run every test with the speed build (smolder --speed) and check its
# output against the same .out (and .err) files the lite build uses.
# The programs in tests\fail must not compile, with the error in .err.
#     powershell -File tests\run_speed.ps1
#     powershell -File tests\run_speed.ps1 --gc-test   (free strings far more often)
$opts = $args
Set-Location (Split-Path $PSScriptRoot)
$tmp = Join-Path $env:TEMP 'smolder_speed_tests'
New-Item -ItemType Directory -Force $tmp | Out-Null
$pass = 0; $fail = 0
foreach ($f in Get-ChildItem tests\*.smd) {
    $out = [IO.Path]::ChangeExtension($f.FullName, '.out')
    if (-not (Test-Path $out)) { continue }
    $msg = & .\smolder.exe --speed @opts "tests\$($f.Name)" -o "$tmp\t.exe" 2>&1
    if ($LASTEXITCODE -ne 0) {
        "FAIL $($f.Name): does not build: " + ($msg | Out-String).Trim()
        $fail++
        continue
    }
    $in = [IO.Path]::ChangeExtension($f.FullName, '.in')
    $redir = if (Test-Path $in) { "< `"$in`"" } else { '< nul' }
    cmd /v:on /c "`"$tmp\t.exe`" $redir > `"$tmp\t.txt`" 2> `"$tmp\t.err`" & echo exit !errorlevel!>> `"$tmp\t.txt`""
    $ok = $true
    fc.exe /b "$tmp\t.txt" $out > $null
    if ($LASTEXITCODE -ne 0) { "FAIL $($f.Name): output differs"; $ok = $false }
    $err = [IO.Path]::ChangeExtension($f.FullName, '.err')
    if (Test-Path $err) {
        fc.exe /b "$tmp\t.err" $err > $null
        if ($LASTEXITCODE -ne 0) { "FAIL $($f.Name): error text differs"; $ok = $false }
    }
    if ($ok) { $pass++ } else { $fail++ }
}
# Compile errors come from the same front end, but check them here too:
# --speed must not get further than the lite build does.
foreach ($f in Get-ChildItem tests\fail\*.smd -ErrorAction SilentlyContinue) {
    $rel = "tests\fail\$($f.Name)"
    $err = [IO.Path]::ChangeExtension($f.FullName, '.err')
    cmd /c ".\smolder.exe --speed `"$rel`" -o `"$tmp\t.exe`" > nul 2> `"$tmp\t.err`""
    if ($LASTEXITCODE -eq 0) { "FAIL $($f.Name): compiles, but should not"; $fail++; continue }
    fc.exe /b "$tmp\t.err" $err > $null
    if ($LASTEXITCODE -eq 0) { $pass++ } else { "FAIL $($f.Name): the error differs"; $fail++ }
}
"speed build: $pass passed, $fail failed"
