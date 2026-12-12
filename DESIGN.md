# Smolder design: speed and size

Goal (2026-12-10): the smallest .exe files we can make, a compiler
that builds large programs much faster than C or C++ compilers, and
fast programs.

## Where we are

Measured on this PC. Compile time is for the whole build, writing the
.exe included. There is no separate link step.

| | Smolder | gcc -O0 | gcc -O2 |
|---|---|---|---|
| hello world .exe | 1,024 bytes | ~50 KB+ | ~50 KB+ |
| compile 450,000 lines | 0.6 s | | |
| fib(36), recursion | 74 ms | 71 ms | 25 ms |
| 400M-step loop | 195 ms | 481 ms | 288 ms |
| game: f64 physics, 1,000 balls x 20,000 steps | 93 ms (was 134) | 117 ms | 28 ms |
| sieve: 20M-item list of bool | 197 ms (was 499) | 209 ms | 97 ms |
| print 20,000 lines | 32 ms | | |

Measured 2026-12-11 with `bench\run.ps1` (best of 3; the programs are in
`bench/`). The sieve's "was" is before bool list items took 1 byte.

Where the rest of the gap to gcc -O2 is:
- Calls: arguments go through the stack, and every function sets up
  a frame. (game: 20 million method calls)
- Expressions: every value passes through rax, and every f64 goes in
  and out of an SSE register for each operation.
- The sieve's inner loop checks the index and reloads the list's
  header on every pass.

`smolder file.smd --stats` shows the size of each part of the .exe and
how many functions were used.

Run `tests\run.bat` after every change. It checks that the output
of each program is unchanged.

## Why Smolder can compile fast (design rules)

These are rules for the language. They keep compiling fast no matter
how big a program gets.

1. **No headers, no textual `#include`.** C and C++ re-read the same
   headers for every file. Smolder reads each module once.
2. **Declarations can be in any order.** No forward declarations and
   no need to read files twice.
3. **Generics stay simple.** No C++-style templates that can run code
   at compile time without limit.
4. **No separate linker.** The compiler writes the .exe directly.
5. **Every stage is linear.** Each stage looks at each token or node
   a fixed number of times. Never add a step that is slower than
   linear in program size.
6. **Modules can be checked and compiled in parallel.** A module's
   public interface is known from its declarations alone.

## Plan

Ordered by value for effort. Each step is measured before and after.

### Size of the .exe

- [x] One section for code and read-only data (saves 512 bytes).
- [x] Shortest instruction forms (8-bit offsets and immediates).
- [x] Only emit functions that are reachable from `main`. This matters
      once libraries exist: unused library code costs nothing.
- [x] Global variables take no space in the file (zero-filled section).
- [ ] Leave out `sub rsp, 0` in functions with no locals (7 bytes each).
- [ ] Short jumps (2 bytes instead of 5-6) where the target is close.
- [ ] Share runtime helpers; never inline big helpers.
- [ ] Optional `--tiny` mode: smaller-than-standard PE alignment
      (~400 byte hello world). Not the default, because antivirus
      programs often flag unusual .exe layouts.

### Compile speed

- [ ] Benchmark file and timer built in: `smolder --time big.smd`.
- [ ] Arena allocation for AST nodes (one big block, no `new` each).
- [ ] Intern names: compare numbers, not strings, in the checker.
- [ ] Replace `std::map` lookups with flat hash tables.
- [ ] Generate code for functions on several threads, then join.
- [ ] Cache compiled modules so unchanged libraries are not rebuilt.

### Speed of the output

- [x] Use numbers and variables straight from instructions.
- [x] Conditions jump directly on the comparison.
- [x] Loops test at the bottom (one jump per pass).
- [x] Keep the most used simple variables in registers (rbx, r12-r15),
      loop variables first.
- [ ] Pass the first 4 arguments in registers.
- [x] Keep f64 values in SSE registers across operations, with numbers
      and variables taken straight from memory (game 134 -> 93 ms).
- [x] Store bool, u8 and i8 list items as 1 byte (sieve 499 -> 194 ms).
- [ ] Skip the frame setup in small functions that need none.
- [x] Buffer output: one write per `print` line (and one per game
      frame), not one per piece.
- [ ] Inline small functions.
- [ ] Turn `x / 8`, `x * 8` into shifts where safe.
- [x] A release build that spends compile time on speed: `smolder
      --speed` (Smolder Speed) hands the program to LLVM's clang -O2.
      The default build stays fast.

The default build will always favour compile speed. `--speed` is where
slower optimizations go, so day-to-day builds stay instant.
