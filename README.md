<p align="center"><img src="assets/social-preview.png" alt="Smolder"></p>
 

<p align="center">
  <a href="https://github.com/SwankyMan88/Smolder/releases/latest"><b>Download SmolderSetup.exe</b></a>
  &nbsp;·&nbsp; <a href="SYNTAX.md">Learn the language</a>
  &nbsp;·&nbsp; <a href="CHEATSHEET.md">Cheat sheet</a>
  &nbsp;·&nbsp; <a href="examples">Examples</a>
  &nbsp;·&nbsp; <a href="CONTRIBUTING.md">Contribute</a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-Windows%20x64-0078d6" alt="Windows x64">
  <img src="https://img.shields.io/badge/hello%20world-1%20KB-f26b1d" alt="hello world 1 KB">
  <img src="https://img.shields.io/badge/compiler-one%20C%2B%2B%20file-555" alt="one C++ file">
  <img src="https://img.shields.io/badge/license-MIT-green" alt="MIT license">
</p>

---

Smolder is a programming language that is easy to read and quick to run.
The whole compiler is **one C++ file**. It turns your `.smd` program
straight into a Windows `.exe`: no C compiler, no LLVM, no linker, and
nothing else to install.

```
Player :: struct {
    name = "Hero"
    hp = 100
}

main :: fn() {
    var party = [Player{ name = "Ada" }, Player{ name = "Linus", hp = 80 }]
    for p in party {
        print("{p.name} has {p.hp} HP")
    }
}
```

```
> smolder run party.smd
Ada has 100 HP
Linus has 80 HP
```

## Why Smolder?

- **Tiny programs.** Hello world is a 1 KB `.exe`.
- **Very fast builds.** 140,000 lines compile in half a second.
- **Simple to read.** No semicolons, no header files, types worked out
  for you, `"{x}"` inside strings.
- **Made for games.** Frame loops, keys, colors and timing are built in,
  and [raylib](https://www.raylib.com) is ready to use for a real window,
  images and sound.
- **Safe by default.** A bad list index, an empty `pop()` or a division
  by zero stops with `file:line:col: error:` instead of a mystery crash.
- **Calls any Windows DLL** with `extern`, using C layouts, and hands C
  functions to call back (`extern fn`), like a window procedure.
- **A built-in profiler** that shows, in VS Code, where the time goes.
- **Every core at work.** `parallel_for` splits a loop over all the
  cores: the physics benchmark runs 4× faster on a 6-core Ryzen 5 5500.

## How it compares

<p align="center"><img src="docs/images/exe-size.svg" alt="Hello world .exe size: Smolder 1 KB, g++ 18 KB, g++ static 1,013 KB" width="760"></p>
<p align="center"><img src="docs/images/compile-speed.svg" alt="Compile time for 140,000 lines: Smolder 0.5 s, g++ -O0 7.0 s, g++ -O2 39.4 s" width="760"></p>
<p align="center"><img src="docs/images/run-speed.svg" alt="Run time: Smolder Lite and Speed against g++ -O0 and -O2 on four programs" width="760"></p>

Smolder Lite beats unoptimized C++ on all four programs except calls,
where it is even. Smolder Speed beats gcc -O2 on three of the four: the
loop (165 ms against 288), fib (5 against 24: LLVM puts the function
inside a copy of itself and shares the repeated call) and the physics
(25 against 28). On the sieve it is within 6% (96 against 91). The
programs are in [bench/](bench), and `bench\run.ps1` measures them.

### The same program, side by side

<table>
<tr><th>Smolder</th><th>C++</th></tr>
<tr>
<td>

```
Shape :: enum { Circle, Square }

area :: fn(s: Shape, size: f64) {
    match s {
        .Circle => return PI * size * size
        .Square => return size * size
    }
}

main :: fn() {
    var sizes = [1.0, 2.5]
    for x in sizes {
        print("{area(.Circle, x)}")
    }
}
```

</td>
<td>

```cpp
#include <cstdio>
#include <numbers>
#include <vector>

enum class Shape { Circle, Square };

double area(Shape s, double size) {
    switch (s) {
    case Shape::Circle:
        return std::numbers::pi * size * size;
    case Shape::Square:
        return size * size;
    }
    return 0;
}

int main() {
    std::vector<double> sizes = {1.0, 2.5};
    for (double x : sizes)
        std::printf("%g\n", area(Shape::Circle, x));
}
```

</td>
</tr>
</table>

| | Smolder | C++ |
|---|---|---|
| Files to install | 1 compiler `.exe` | compiler, linker, headers, libraries |
| Hello world `.exe` | 1 KB | 18 KB to 1 MB |
| Header files | none: `name :: import "file"` | `#include` and `.h` files |
| Missing `match` / `switch` case | compile error | warning, if enabled |
| Bad index | clear error with the line | undefined behavior |
| Memory | `new` / `free` / `defer` | `new` / `delete`, RAII, smart pointers |
| Templates, classes, inheritance | not (yet) | yes |
| Platforms | Windows x64 | everywhere |

See [docs/CPP_COMPARISON.md](docs/CPP_COMPARISON.md) for everything C++
has that Smolder doesn't yet. It's a good place to find something to
build.

## Two downloads: Lite and Speed

| | Smolder Lite | Smolder Speed |
|---|---|---|
| Download | `SmolderSetup.exe` (4 MB) | `SmolderSpeed.zip` (75 MB) |
| Makes the .exe with | Smolder's own code generator | LLVM (clang -O2 and lld), with `smolder --speed` |
| Build time | about 0.02 s (swarm.smd too) | about 0.3 s (swarm.smd 0.5 s) |
| Hello world | 1 KB | 7 KB |
| Program speed | around gcc -O0 | around gcc -O2, often faster |
| swarm.smd, 20,000 birds | 197 fps | 344 fps |

Both use the same language and the same compiler; Speed adds an
`llvm` folder and the `--speed` option. Lite stays the everyday tool;
Speed is for the finished game. Every test and example builds and runs
the same with both (`tests\run.bat` and `tests\run_speed.ps1`).

## Install

1. Download **SmolderSetup.exe** from the
   [latest release](https://github.com/SwankyMan88/Smolder/releases/latest).
2. Run it and click through. No admin rights and no internet needed.
   You pick the folder and whether to:
   - put `smolder` on your PATH,
   - give `.smd` files the Smolder icon (they open in VS Code),
   - install the VS Code extension: colors, and **Run**, **Build** and
     **Profile** buttons.
3. Open a new terminal and try it:

```
smolder run game.smd             build and run
smolder game.smd                 build game.exe
smolder --window game.smd        a game without a console window
smolder run --profile game.smd   see where the time goes
```

To remove Smolder, use **Settings › Apps** like any other program. Your
own `.smd` files are never touched.

`SmolderSetup.exe /S` installs with the default choices and no windows.

## Learn

| | |
|---|---|
| [SYNTAX.md](SYNTAX.md) | The whole language, with examples. |
| [examples/](examples) | Hello world, console games (`catch.smd`), a to-do list (`todo.smd`), window games with raylib (`window.smd`, `breakout.smd`), and `swarm.smd`: 20,000 flocking birds at about 200 fps, on every core. |
| [DESIGN.md](DESIGN.md) | How Smolder stays small and fast, and what's next. |

## Build it yourself

You need [MinGW-w64](https://www.mingw-w64.org) g++ (C++20).

```
build.bat                   makes smolder.exe
tests\run.bat               runs the tests
installer\build_setup.bat   makes SmolderSetup.exe
```

## Contributing

Smolder is open to everyone. Bug reports, examples, docs and compiler
work are all welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md), then open
an issue or a pull request. Every change is reviewed before it is
merged.

## License

Smolder is under the [MIT license](LICENSE).
raylib (`lib/raylib.dll`) is by Ramon Santamaria and others, under the
zlib license ([lib/raylib_LICENSE.txt](lib/raylib_LICENSE.txt)).
