# Smolder compared with C++

This page compares Smolder with C++ (C++23) and lists what C++ has that
Smolder doesn't yet have. Each missing item was checked against the
current compiler. It's also a list of things to build: if you want to
work on one, open an issue first so we can agree on the syntax.

**Legend:** ✅ Smolder has it · 🟡 partly · ❌ not yet · ➖ left out on purpose

## What Smolder already has

| C++ | Smolder | |
|---|---|---|
| `int`, `double`, `bool`, `std::string` | `int`, `f64`, `bool`, `str` | ✅ |
| `struct` with default member values | `struct` with field defaults | ✅ |
| member functions, `this` | methods with `self: ^T` or `self: T` | ✅ |
| static member functions | `Player.new(...)` | ✅ |
| `enum class` + `switch` | `enum` + `match`; a missing case is an error | ✅ |
| `switch` on strings | `match` on strings | ✅ (C++ can't) |
| `std::vector<T>` | `[]T` lists | ✅ |
| `std::array<T, N>` | `[N]T` arrays | ✅ |
| `new` / `delete`, raw pointers | `new(T)`, `free(p)`, `^T`, `nil` | ✅ |
| scope-exit cleanup (RAII) | `defer` | 🟡 explicit, not automatic |
| `constexpr` constants | `NAME :: value`, worked out while compiling | ✅ |
| `#include` / modules | `name :: import "file"` | ✅ |
| `std::format` / `printf` | `"{x}"` interpolation | ✅ |
| range `for` | `for x in list`, `for i in 0..10` | ✅ |
| `extern "C"` + DLL calls | `extern "dll" "Sym" fn(...)`, `extern struct` | ✅ |
| C function pointers, callbacks to C | `extern fn(i32) -> i32`, `Name(address)` | ✅ |
| `std::fstream`, `std::getline` | `read_file`, `write_file`, `read_line` | ✅ |
| bounds-checked access (`.at()`) | every index is checked | ✅ always on |
| bitwise `& \| ^ ~ << >>`, `0b` literals | `& \| ~ << >>`, `0b1010` (`~` is xor too) | ✅ |
| `c ? a : b` | `if c { a } else { b }` | ✅ |
| `std::tuple` returns + `auto [x, y] = f()` | `-> (int, str)`, `var x, y = f()` | ✅ |
| `std::swap(a, b)` | `a, b = b, a` | ✅ |
| `int8_t` ... `uint32_t`, `float` | `i8` ... `u32`, `f32`, with wrapping like C | ✅ |
| `a < b` on `std::string` | `<` `<=` `>` `>=` on `str` | ✅ |
| Function pointers, `std::function` | `var f = double`, type `fn(int) -> int` | ✅ |
| Lambdas and closures (`[=](int x) { ... }`) | `fn(x: int) { x + n }`, capturing by copy | ✅ |
| Function templates | `first :: fn<T>(list: []T) -> T`, a copy per type | ✅ |
| `std::sort` with a comparator | `list.sort_by(fn(a: T, b: T) { ... })`, stable | ✅ |

## What's missing

### Language

| C++ feature | In Smolder | Notes |
|---|---|---|
| `uint64_t` | ❌ | `u64` is planned; `int` is a signed 64-bit integer. |
| Packed small values (`std::vector<uint8_t>` is 1 byte per item) | 🟡 | `[]u8`, `[]i8` and `[]bool` are 1 byte per item; 16- and 32-bit items still take 8. |
| Methods as values (`&Player::heal`) | ❌ | Wrap them in a plain function for now. |
| Class templates (generic structs) | ❌ | Generic functions work (`fn<T>(list: []T) -> T`); generic structs don't yet. |
| Function overloading | ➖ | One name, one function: easier to read and to search. |
| Operator overloading | ❌ | Handy for `Vec2 + Vec2` in games. |
| Classes with inheritance, `virtual` | ➖ | Planned instead: interfaces or tagged unions. |
| `union` / `std::variant` | ✅ | Enums with values: `Circle(radius: f64)`, taken apart with `match`. |
| References (`T&`) | 🟡 | Lists are shared; `self: ^T` methods change the value. |
| `const` variables and parameters | ❌ | Only compile-time `::` constants. |
| Exceptions (`try` / `throw`) | ➖ | Plan: return an error value instead. |
| `goto` | ➖ | Named loops cover its main use: `outer: for ...` and `break outer`. |
| `static_assert`, compile-time functions | 🟡 | Constants are worked out at compile time; functions aren't run there. |
| Namespaces | 🟡 | Each import is its own namespace (`mathx.add`). |
| Character type `char` | 🟡 | `'a'` is an int; `char(97)` makes a string. |
| Inline assembly | ❌ | |
| Attributes (`[[nodiscard]]`, etc.) | ❌ | |

### Standard library

| C++ | In Smolder | Notes |
|---|---|---|
| `std::unordered_map` | ✅ | `map[K]V` with int, str, enum or bool keys; about 2.5× the time of g++ -O2 on 1M inserts and 2M lookups. |
| `std::map` (sorted keys) | ❌ | `map` keeps the order keys were added; sort the keys to walk them in order. |
| `std::sort` | ✅ | `list.sort()` for numbers and strings (introsort: never slow). |
| `std::find`, the rest of `<algorithm>`, custom sort orders | ❌ | Custom orders need function pointers. |
| `std::set` | ❌ | |
| `std::thread`, `std::mutex`, parallel loops | ✅ | `thread(fn() {...})`, `t.wait()`, `new_lock()`, `parallel_for`. No atomics yet. |
| `std::chrono` dates and times | 🟡 | `time_ms()`, `delta_time()` only. |
| `<filesystem>`: folders, listing files | ✅ | `list_dir`, `make_dir`, `is_dir`, `remove_dir`. |
| `<random>` with seeds | 🟡 | `random`, `random_f64`; no way to set the seed. |
| Command-line arguments (`argc`, `argv`) | ✅ | `args()` gives a `[]str` of the words after the program's name. |
| Environment variables, running other programs | ❌ | |
| Networking | ➖ | Not in C++ either; reachable through DLLs. |
| `std::string_view` | ✅ | `slice` makes no copy. |

### Tools and platforms

| C++ | In Smolder | Notes |
|---|---|---|
| Optimizer (`-O2`) | ❌ | Biggest speed win left; see [DESIGN.md](../DESIGN.md). |
| Debugger support (PDB / DWARF) | ❌ | Run-time errors already name the line. |
| Linux and macOS | ❌ | Needs an ELF / Mach-O writer and new system calls. |
| ARM64 | ❌ | |
| Separate compilation, `.lib` / `.dll` output | ❌ | Whole programs compile so fast this matters less. |
| Package manager | ❌ | |
| Formatter, language server | 🟡 | VS Code colors, snippets, problems and profiler; no completion yet. |

## Suggested order

1. ~~Bitwise operators~~, ~~`if` as an expression~~, ~~`f32` / small
   ints~~ (all done; packing small values into 1, 2 or 4 bytes is next
   for them).
2. ~~Multiple return values~~ (done).
3. ~~Hash map~~ and ~~`sort`~~ (both done).
4. ~~Function pointers~~, ~~closures~~ (done).
5. ~~Enums with data~~ (done).
6. ~~Generic functions~~ (done); generic structs next.
7. ~~Command-line arguments~~, ~~folders~~ (done); threads need a
   thread-safe run time first.
8. Speed: packing small values, faster calls, the optimizer. Then Linux.
