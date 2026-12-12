# Time each benchmark in Smolder (lite and --speed) and in C (gcc -O0 and -O2).
# Run from the project folder: powershell -File bench\run.ps1
$ErrorActionPreference = 'Stop'
$tmp = Join-Path $env:TEMP 'smolder_bench'
New-Item -ItemType Directory -Force $tmp | Out-Null
function best($exe) {
    $t = 1e9
    for ($k = 0; $k -lt 3; $k++) {
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $out = & $exe
        $t = [math]::Min($t, $sw.Elapsed.TotalMilliseconds)
    }
    "{0,6:N0} ms  ({1})" -f $t, $out
}
foreach ($b in 'fib', 'loop', 'game', 'sieve', 'matmul') {
    & .\smolder.exe "bench\$b.smd" -o "$tmp\$b.exe" | Out-Null
    & .\smolder.exe --speed "bench\$b.smd" -o "$tmp\$b-speed.exe" | Out-Null
    gcc -O0 -o "$tmp\$b-O0.exe" "bench\$b.c"
    gcc -O2 -o "$tmp\$b-O2.exe" "bench\$b.c"
    "$b"
    "  smolder  " + (best "$tmp\$b.exe")
    "  --speed  " + (best "$tmp\$b-speed.exe")
    "  gcc -O0  " + (best "$tmp\$b-O0.exe")
    "  gcc -O2  " + (best "$tmp\$b-O2.exe")
}

# The physics benchmark split over all the cores with parallel_for.
& .\smolder.exe "bench\game_threads.smd" -o "$tmp\game_threads.exe" | Out-Null
"game on all cores"
"  smolder  " + (best "$tmp\game_threads.exe")
