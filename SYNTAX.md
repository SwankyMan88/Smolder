# Smolder syntax (draft)

Status: the design below is agreed. Not all of it is built yet.

Name: Smolder (called Ember until 2026-12-10). File extension: `.smd`.

Decided (2026-12-10):
- Parameter types are required; return types are inferred.
- A `match` that misses a case is a compile error.
- No semicolons.
- Memory: `new`/`free` and `defer` for lists and values; strings made at
  run time are freed for you.

Working today:
- Functions with parameters and return values, recursion.
- Constants (`MAX_HP :: 100`), worked out while compiling.
- `var`, `=`, `+=` `-=` `*=` `/=`.
- Types `int`, `bool`, `str`.
- Math `+ - * / %`, comparisons, `&& || !`.
- Bits: `& | ~ << >>`, `~x`, `&= |= ~= <<= >>= %=`, and `0b1010`
  (see "Bits" below).
- `if` as a value: `var x = if a { 1 } else { 2 }`.
- `if` / `else if` / `else`, `while`, `for i in a..b` and `a..=b`,
  `break`, `continue`, `return`.
- `print(x)` for any value, and string interpolation inside `print`.
- `main :: fn() -> int` sets the program's exit code.
- Structs with field defaults, struct literals, nested structs,
  passing and returning structs (they are copied).
- Methods (`self: ^T` can change the value, `self: T` gets a copy)
  and functions on a type (`Player.new(...)`).
- Enums, `.Name` when the enum is known, and `match` on enums, ints
  and bools, with several cases per arm (`.A, .B =>`).
- `print` of structs and enums: `Player{hp = 100, name = "Bob"}`.
- Global variables (`var` outside any function).
- Game helpers: `frame`, keys, `draw`, colors, `random`, timing
  (see "Games" below).
- `write(x)`: like `print` without the new line. `exit(code)`.
- `\e` in strings (the escape character, for terminal codes).

- Lists `[]T`, arrays `[N]T`, `for x in list`, `defer`, `free(list)`.
- `"{...}"` strings kept in variables, lists and fields; `s.len`.
- Runtime errors (bad index, empty `pop()`, division by zero) stop
  the program with `file:line:col: error: ...` and exit code 1.

- `f64` decimals, math (`sqrt`, `sin`, `exp`, `log`, `pow`, ...), `PI`,
  `delta_time()` and `random_f64()` for smooth games.

- Imports: programs in several files (`name :: import "file"`).
- Strings: `==`, `+`, `'a'`, `s[i]`, slice, find, split, trim, lines,
  `to_int`/`to_f64`, and `match` on strings.
- Typed input (`read_line`) and files (`read_file`, `write_file`, ...).

- Calling DLLs (`extern`), `extern struct`, and raylib for a real
  window, images and sound. `--window` builds without a console.
- C functions as values (`extern fn`): callbacks that C calls, like a
  window procedure, and calling C through an address, like OpenGL 3.3
  functions from `wglGetProcAddress`.
- A profiler: `smolder run --profile`, and timings in VS Code.

- Pointers: `^T`, `new(T)`, `p^`, `nil`, `free(p)`, for linked
  lists, trees and shared values.

- Several return values (`return a, b`, `var x, y = f()`) and
  setting several at once (`a, b = b, a`).

- Small number types: `i8 i16 i32 u8 u16 u32 f32`, with `u8(x)` and
  friends to convert.

- `list.sort()`, and `<` `<=` `>` `>=` on strings.
- Functions as values: `var f = double`, `fn(int) -> int` types.
- Hash maps: `map[str]int`, `m[k]`, `has`, `remove`, `for k, v in m`.
- Functions written inline: `apply(fn(x: int) { x * 2 }, 5)`.
- Command-line arguments: `args()`.

Not built yet: `u64`.

## Goals

- Easy to read and easy to use.
- Fast when run: static types, compiled straight to x86-64.
- Libraries work: modules for our own code, and direct calls into any Windows DLL.

## Hello world

```
main :: fn() {
    print("Hello, world!")
}
```

## Comments and statements

```
// line comment
/* block comment */
```

There are no semicolons. A new line ends a statement, except when the line
ends with an operator, `,`, `(`, `[` or `{`.

```
var total = a +
    b
```

## Declarations: `::` and `var`

`::` is for things fixed at compile time: constants, functions, structs,
enums and imports. `var` is for values that live and change at run time.

```
MAX_HP :: 100              // constant, inlined at compile time
GRAVITY :: 9.81

var hp = MAX_HP            // type inferred: int
var speed: f64 = 2.5       // type written out
var name: str              // no value: starts as zero ("")
```

Each has a second spelling, so people coming from JavaScript and other
languages feel at home. Use whichever you like; they mean the same.

| | Smolder style | Also allowed |
|---|---|---|
| constant | `MAX_HP :: 100` | `const MAX_HP = 100` |
| variable | `var hp = 100` | `let hp = 100`, `hp := 100` |

```
const TITLE = "Space Rocks"
let lives = 3
score := 0                 // a new variable (with = it would set an old one)
x, y := get_pos()          // several at once
```

Inside a function, `const x = value` makes a variable that cannot be
set again (its value can come from anything, as in JavaScript). At the
top of a file, `const` is a real constant, worked out while compiling,
exactly like `::`. As in JavaScript, a `const` list can still have
items added.

### Global variables

A `var` outside any function is a global: every function can read and
change it.

```
var score = 0
var player: Player          // a struct's defaults

add_score :: fn(n: int) {
    score += n
}
```

Rules:
- Globals get their starting values in order, before `main` runs. A
  starting value can use constants, functions, and the globals above
  it (using a global below it is an error).
- A starting value can call functions. If such a function reads the
  global being set up, that global needs its type written:
  `var a: int = f()`.
- A local variable cannot have the same name as a global (no
  shadowing), but it can reuse a built-in name like `frame` or
  `random`. A program's own function, global or constant can also take
  the name of a library function (`log`, `exp`, `sort_by`...): in that
  program's file, its own wins. Words the compiler handles itself
  (`print`, `new`, `free`...) cannot be taken.
- Globals cost nothing in the .exe file: they live in a section that
  Windows fills with zeros when the program starts.

## Types

| Type | Meaning |
|------|---------|
| `int` | 64-bit signed integer (default for whole numbers); `i64` is the same |
| `i8` `i16` `i32` | smaller signed integers |
| `u8` `u16` `u32` | unsigned integers (`u64` is planned) |
| `f64` | decimal number, 64-bit (`2.5`, `1.5e3`) |
| `f32` | decimal number, 32-bit (like C's `float`) |
| `bool` | `true` / `false` |
| `str` | text (UTF-8 bytes plus a length) |
| `[4]int` | fixed-size array |
| `[]int` | growable list |
| `^Player` | pointer |

### Decimals (f64)

```
var x = 2.5                  // f64
var speed: f64 = 3           // a whole number becomes 3.0 here
x = x * 2 + speed            // so does a whole number next to an f64
var n = 7
var half = f64(n) / 2.0      // an int variable must be changed: f64(n)
var whole = int(3.99)        // 3: int() cuts toward zero
print(0.1 + 0.2)             // 0.3
```

Rules:
- Ints and f64s never mix silently. A whole number written in the
  code (`2`, `-3`, `WIDTH - 1`) becomes an f64 where one is needed;
  it is worked out as an int first, so `WIDTH / 7` is a whole number.
  Int variables need `f64(x)`.
- `+ - * /` and comparisons work on f64; `%` is for ints only.
- Dividing an f64 by zero gives `inf` (or `nan` for 0 / 0), not an
  error. `nan` is equal to nothing, not even itself.
- Printing shows up to 6 decimals without trailing zeros (`3.5`,
  `0.333333`); very big or small numbers get an exponent (`1.5e20`).

| Function | |
|---|---|
| `f64(x)`, `int(x)` | change type (`int()` cuts toward zero) |
| `sqrt(x)` | square root |
| `floor(x)`, `ceil(x)`, `round(x)` | round down, up, to nearest (halves away from zero) |
| `abs(x)` | for ints and f64s |
| `min(a, b)`, `max(a, b)`, `clamp(x, lo, hi)` | for ints or f64s (all the same type) |
| `sin(x)`, `cos(x)` | x in radians |
| `exp(x)`, `log(x)` | e to the power x, and the natural log |
| `tanh(x)`, `pow(a, b)` | for neural networks and curves: `pow(2.0, 0.5)` |
| `PI` | 3.141592653589793 |
| `random_f64()` | from 0 up to (not including) 1 |
| `delta_time()` | seconds the last frame took: `x += speed * delta_time()` |

### Small numbers: `u8`, `i32`, `f32`, ...

For bytes, colors, hashes, and to match C.

```
var r: u8 = 250
r += 10                          // 4: a u8 wraps around, as in C
var h: u32 = 2166136261
h = h * 16777619                 // kept to 32 bits
var x: f32 = 0.1                 // rounded like a C float
var n = 300
var b = u8(n)                    // 44: cut to size
var total = int(r) + n           // change the type to mix
```

Rules:
- Different number types never mix silently: `u8 + int` is an error
  that says which conversion to write: `int(x)`, `u8(x)`, `f32(x)`,
  ... Converting cuts ints to size and decimals toward zero.
- A number written in the code takes the type it meets: `r + 1`,
  `r == 255`, `var c: u8 = 200`. One that does not fit is an error
  (`var c: u8 = 300`), not a surprise.
- Results wrap at run time: `u8` 255 + 1 is 0, `i8` 127 + 1 is -128.
- Indexes, lengths and `for` ranges are `int`.
- In a list or a map, `bool`, `u8` and `i8` items take 1 byte each, so
  a `[]u8` of a million items is 1 MB, and `f32` items take 4 bytes, as
  C's `float` does. Other values (and variables, struct fields and
  arrays) take 8 bytes for now.
- For number crunching (AI, graphics), a `[]f32` is half the memory of a
  `[]f64`, and a `--speed` build works on twice as many items at once.
  Each step is rounded to an f32, as in C, so results match C's `float`.
  `&list[i]` of a `[]f32` gives a `^f32` that C reads as a `float*`;
  `&` of an f32 variable or field is an error (use an f64 there).
- `extern` functions and structs keep using C types as before; there
  a `u8` or `i32` reads as an `int` and an `f32` as an `f64`.

### Bits

For flags, masks, hashing and pixel colors. They work on ints.

```
FLAG_FLY :: 1 << 0
FLAG_SWIM :: 1 << 1

var flags = FLAG_FLY | FLAG_SWIM      // or: set bits
flags &= ~FLAG_SWIM                   // and, not: clear a bit
if flags & FLAG_FLY != 0 { }          // is a bit set?
var mixed = a ~ b                     // exclusive or
var big = x << 4                      // shift left (x * 16)
var small = x >> 4                    // shift right, keeps the sign
var mask = 0b1111_0000                // binary; 0xF0 is hex
```

| Operator | |
|---|---|
| `a & b` | and |
| `a \| b` | or |
| `a ~ b` | exclusive or (xor) |
| `~a` | flip every bit (not) |
| `a << n`, `a >> n` | shift left, shift right |

Rules:
- `~` is both xor and not, as in Odin; `^` already means "pointer".
- Like Go, `&`, `<<` and `>>` bind like `*`, and `|` and `~` like `+`.
  So `flags & FLAG_FLY != 0` means `(flags & FLAG_FLY) != 0`, unlike C.
- `>>` keeps the sign: `-16 >> 2` is `-4`.
- Only the lowest 6 bits of a shift count are used (`1 << 64` is `1`),
  as the processor does.
- For bools, use `&&`, `||` and `!=`; `&` and `|` on bools are errors.
- `_` can split long numbers: `1_000_000`, `0xFF_FF`, `0b1010_0101`.

## Functions

Parameter types are required. The return type is inferred from the body,
except for recursive functions, which must write it.
The last expression in a function body is its result. `return` also works.

`main` returns nothing unless it says `-> int`; then the value is the
program's exit code.

Loop variables (`for i in ...`) cannot be assigned to.

```
add :: fn(a: int, b: int) { a + b }

keep_in :: fn(x: int, lo: int, hi: int) -> int {   // like the built-in clamp
    if x < lo { return lo }
    if x > hi { return hi }
    x
}
```

### Multiple return values

```
get_pos :: fn() -> (int, int) {
    return 3, 4
}

var x, y = get_pos()
var _, only_y = get_pos()   // _ ignores a value

var lo, hi = 1, 10          // several variables at once
lo, hi = hi, lo             // swap
x, _ = get_pos()            // set existing variables
```

Rules:
- The return types can be left out: `div_mod :: fn(a: int, b: int) { return a / b, a % b }`.
- Values can be any type: `-> (str, Vec2, bool)`.
- `return f()` passes on all of f's values.
- The values must be taken apart: `var p = get_pos()` and
  `print(get_pos())` are errors that say how many names to use.
- In `a, b = b, a`, all the values on the right are worked out first,
  so swapping works.
- Global variables are still declared one at a time.

### Generic functions: `fn<T>`

A function can work for any type. Name the types in angle brackets
after `fn`, then use them like any other type.

```
first :: fn<T>(list: []T) -> T { list[0] }

map_to :: fn<A, B>(list: []A, f: fn(A) -> B) -> []B {
    var out: []B
    for x in list { out.add(f(x)) }
    out
}

print(first([3, 1, 4]))                          // 3
print(first(["a", "b"]))                         // a
print(map_to([1, 2], fn(x: int) { x * 10 }))     // [10, 20]

players.sort_by(fn(a: Player, b: Player) { a.score > b.score })
```

Rules:
- The types come from the arguments of each call. Each set of types
  gets its own compiled copy, so generic code is as fast as written-out
  code.
- `list.sort_by(less)` sorts any list in your own order (`less(a, b)` is
  true when a goes first). Equal items keep their order.
- Generic structs, methods and generic functions as values are not
  supported yet.

### Functions as values

A function's name without `()` is a value. Its type is written
`fn(int, int) -> int` (or `fn(str)` when it gives nothing back).

```
double :: fn(x: int) -> int { x * 2 }
square :: fn(x: int) -> int { x * x }

apply :: fn(f: fn(int) -> int, x: int) -> int { f(x) }

var f = double
print(f(21))                      // 42
print(apply(square, 5))           // 25
var steps = [double, square]      // a list of functions
print(steps[1](3))                // 9

Button :: struct {
    on_click: fn(int) -> str      // a function in a field
}
```

Rules:
- Functions are compared with `==` and printed as their type.
- A function value that was never set (a field or a `var` with no
  value) stops the program with an error when called.
- Methods and `extern` functions cannot be values yet; wrap them in a
  small function. (For a function C calls, see `extern fn` under
  "Calling Windows DLLs".)

A function can also be written right where it is used (a lambda):

```
print(apply(fn(x: int) { x * 2 }, 21))           // 42
var evens = keep(nums, fn(x: int) { x % 2 == 0 })
var t = Timer{ on_done = fn(s: int) { print("done after {s}s") } }
```

It is written like any function, with parameter types, and its last
value is its result. It can use the variables around it (a closure):

```
make_adder :: fn(n: int) -> fn(int) -> int {
    fn(x: int) { x + n }
}
var add5 = make_adder(5)
print(add5(1))                     // 6
var limit = 3
var big = keep(nums, fn(x: int) { x > limit })
```

The variables it uses are **copied when the fn is made**: changing
`limit` afterwards does not change the fn. Changing a plain variable
(or a struct's field) inside would change only the copy, so it is an
error; keep the value behind a pointer, which every fn shares, or make
it a global:

```
var count = new(int)
let bump = fn() { count^ += 1 }    // count += 1 would be an error
```

A list, a map or a pointer copy still points to the same data, so the
fn can add to an outer list.

## Strings

Anything in `{ }` inside a string literal is evaluated and inserted.
Write `{{` and `}}` for literal braces.

```
print("HP: {hp}/{MAX_HP}")
var title = "Level {level}"        // kept: usable any time later
var full = first + " " + last      // + joins strings
if name == "Robin" { }             // == and != compare the text
if a < b { }                       // < <= > >= put them in order
print(title.len)                   // length in bytes
```

Escapes: `\n` new line, `\t` tab, `\"` quote, `\\` backslash, `\e`
escape (for terminal codes).

Characters: `'a'` is the number of a character (97), an int. `s[i]` is
the number of the character at index i. `char(97)` makes `"a"`.

```
if line[0] == '#' { }              // a comment line
var upper = char(c - 'a' + 'A')
```

| Method | |
|---|---|
| `s.len` | length in bytes |
| `s.slice(a, b)` | the part from a up to (not including) b |
| `s.find(x)`, `s.find_from(x, i)` | where x is, or -1 |
| `s.contains(x)`, `s.starts_with(x)`, `s.ends_with(x)` | |
| `s.split(",")` | `"a,b".split(",")` is `["a", "b"]` |
| `s.lines()` | the lines, without `\n` or `\r\n` |
| `s.trim()` | without spaces and new lines at both ends |
| `s.is_int()`, `s.to_int()` | `"42".to_int()` is 42; 0 if not a number, or too big for an int (`is_int` is false then) |
| `s.try_int()`, `s.try_f64()` | the number and whether the text was one: `let n, ok = "abc".try_int()` gives 0, false; `"0"` gives 0, true |
| `s.is_f64()`, `s.to_f64()` | `"2.5".to_f64()` is 2.5 |

`match` works on strings (it needs an `else` arm):

```
match command {
    "go", "walk" => move()
    "quit" => break
    else => print("unknown command")
}
```

Rules:
- Strings cannot be changed in place (`s[0] = 'x'` is an error); make
  a new one with `+` or `"{...}"`.
- `slice` makes no copy, and a bad index or slice stops the program
  with an error naming the line.
- Most string methods are written in Smolder, in the built-in library.

## Typed input and files

```
write("Your name? ")
var name = read_line()             // without the line ending
if input_ended() { }               // no more input (Ctrl+Z, or the end of a file)

write_file("save.txt", "level 3\n")    // true if it worked
append_file("save.txt", "score 40\n")
var text = read_file("save.txt")       // "" if it cannot be read
let text, ok = try_read_file("save.txt")  // ok is false if it is missing
for line in text.lines() { }
file_exists("save.txt")                // true for a file or a folder
is_file("save.txt")                    // true only for a file
delete_file("save.txt")
```

Folders:

```
make_dir("saves")                  // true if it was made
make_dir("saves\\2026\\june")       // folders above it are made too
if is_dir("saves") { }
for name in list_dir("saves") { }  // files and folders, sorted, without . and ..
remove_dir("saves")                // only when it is empty
```

Command-line arguments: `args()` gives the words typed after the
program's name, as a `[]str`. `"Quoted words"` stay together.

```
// game.exe level2 "hard mode"   or   smolder run game.smd level2 "hard mode"
for word in args() {
    print(word)                    // level2, then hard mode
}
```

Options for the compiler go before the file name (`smolder run
--profile game.smd`); words after it go to the program.

File names are relative to the folder the program runs in, and may use
any letters (`"café.txt"`, `"日本\\スコア.txt"`). `\\` and `/` both
separate folders, a slash at the end of a folder name is fine, and `""`
is the current folder. `read_line`
writes out any waiting output first, so a prompt made with `write`
shows before the user types. See `examples/todo.smd`.

## Lists and arrays

`[]T` is a list that grows. `[N]T` is an array of exactly N values.

```
var stars: []Star                  // an empty list
var nums = [5, 3, 8]               // a list of int
nums.add(1)                        // at the end
nums.insert(0, 9)                  // at index 0; later ones move up
nums.remove(2)                     // later ones move down
var last = nums.pop()              // take the last one off
nums.clear()                       // empty it, keep its memory
nums.sort()                        // smallest first (numbers and strings)
free(nums)                         // empty it, give its memory back
print(nums.len)

var grid: [3][3]int                // arrays start as zeros
grid[1][2] = 5
var row: [3]int = [1, 2, 3]

for s in stars {                   // s is the element itself:
    s.y += 1                       // this changes the list
}
for s, i in stars { }              // with its index
```

Rules:
- Indexes start at 0 and are checked: a bad index stops the program
  with an error naming the line.
- **Lists are shared, like in Python.** `var b = a` and passing a list
  to a function give the same list, so `spawn(stars)` can add to the
  caller's list. Struct fields that are lists are shared the same way
  when the struct is copied.
- **Arrays are values, like structs:** `var b = a` copies them.
- `[a, b]` makes a list, or an array when an array type is expected.
- Do not add to or remove from a list while a `for x in` loop runs over
  it; use an index loop (`while i < list.len`) for that.
- Printing shows `[1, 2, 3]`.

## Maps

`map[K]V` holds values found by a key: a hash map, like Python's dict
or C++'s `unordered_map`.

```
var ages: map[str]int              // an empty map
ages["Ada"] = 36                   // add or change
print(ages["Ada"])                 // 36
print(ages["nobody"])              // 0: a missing key reads as the zero value
if ages.has("Ada") { }
ages.remove("Ada")
print(ages.len)
ages.clear()

for name, age in ages {            // in the order the keys were added
    print("{name} is {age}")
}
for name in ages { }               // just the keys

var counts: map[str]int
for w in text.split(" ") {
    counts[w] += 1                 // counting words: a new key starts at 0
}

var stock: map[int]Item
stock[7].count += 1                // change a field in place
var groups: map[str][]int
groups["odd"].add(3)               // a new key gets an empty list
```

Rules:
- Keys can be ints (of any size), strings, enums or bools; values can
  be anything.
- **Maps are shared, like lists:** `var b = a` and passing a map to a
  function give the same map.
- Reading a missing key does not add it; writing to it, changing a
  field of it or calling a list method on it does.
- Removing a key moves the last-added entry into its place, so the
  order of a `for` loop can change after a remove.
- Do not add or remove keys inside a `for` loop over the same map.
- The map needs to be in a variable (or a field) for `m[k]`, not the
  result of a call.
- Printing a map shows `{"Ada": 36, "Linus": 21}`.

## Control flow

```
if hp <= 0 {
    print("dead")
} else if hp < 20 {
    print("low")
} else {
    print("ok")
}

while hp > 0 {
    hp -= 1
}

for i in 0..10 { }          // 0 to 9
for i in 0..=10 { }         // 0 to 10
for enemy in enemies { }
for enemy, i in enemies { } // with index

break
continue
```

### Named loops

A loop can have a name, so `break` and `continue` can leave or go on
with an outer loop:

```
outer: for y in 0..10 {
    for x in 0..10 {
        if grid[y][x] == target {
            break outer            // leaves both loops
        }
    }
}
rows: while more() {
    for cell in row {
        if cell.bad { continue rows }
    }
}
```

### `if` as a value

`if` can give a value, like `?:` in C. Each branch holds one value,
and the `else` is required.

```
var label = if hp > 50 { "fine" } else { "hurt" }
var dir = if x > 0 { 1 } else if x < 0 { -1 } else { 0 }
print("you are {if alive { "alive" } else { "gone" }}")
```

Only the branch taken runs. Both branches must give the same type (a
whole number joins an f64: `if a { 2 } else { 3.5 }` is an f64).

An `if` / `else` at the end of a function gives the function's result,
and those branches can be whole blocks:

```
grade :: fn(score: int) {
    if score >= 90 {
        "A"
    } else {
        var gap = 90 - score
        "{gap} points to an A"
    }
}
```

## Structs

Fields can have default values. Fields with no default start as zero.

```
Player :: struct {
    hp = 100
    name = "Bob"
    speed: f64 = 2.5
    pos: Vec2
}

var p = Player{ name = "Robin" }   // hp = 100, speed = 2.5
p.hp -= 10
var q: Player                      // all defaults
```

Fields in a literal can be split by `,` or by new lines. A field
default is a value worked out when compiling (a number, string, bool,
enum member, constant, or math on those), or a struct literal made of
them: `pos = Vec2{ x = 1.0 }`. A list field starts empty.

Structs are values: `var b = a` copies, and a function gets its own
copy of a struct argument.

In the head of `if`, `while`, `for` and `match`, the `{` starts the
block, so a struct literal there needs `( )`:
`if (Vec2{ x = 1 }).x == p.x { ... }`.

### Methods

`self: ^Player` lets the method change the player. `self: Player`
gets a copy. A function on a type without `self` is called on the
type's name.

```
Player.heal :: fn(self: ^Player, n: int) {
    self.hp += n
}

Player.new :: fn(name: str) {
    Player{ name = name }
}

var p = Player.new("Robin")
p.heal(5)
```

## Pointers

A `^Player` points to a `Player` kept on the heap. Copying a pointer
does not copy the player: both point to the same one. Use them for
values that link to each other (lists of nodes, trees) or that
several places share.

```
Node :: struct {
    value: int
    next: ^Node          // starts as nil
}

var a = new(Node)                // a Node with its defaults
var b = new(Node{value = 5})     // that value, on the heap
a.next = b                       // fields work through the pointer
print(a.next.value)              // 5

var n = new(int)
n^ = 7                           // p^ is the value itself
n^ += 1
var copy = b^                    // a copy of the whole Node

if a.next != nil { ... }
free(a)                          // give it back; a becomes nil
```

Rules:
- `new(T)` and `new(T{...})` make a value on the heap and give its
  pointer. `free(p)` gives the memory back and sets `p` to nil
  (other pointers to it must not be used after that). Lists inside
  it are not freed: free them first.
- `nil` is a pointer to nothing, and the starting value of every
  pointer. It needs a known pointer type: `var p: ^Node = nil`, not
  `var p = nil`.
- Using a nil pointer (`p.x`, `p^`, a method) stops the program with
  `error: the pointer is nil`.
- Pointers can be compared with `==` and `!=`. `print` shows `nil`
  or the type, like `^Node` (not the value, since nodes can point in
  a circle).
- A method's `self: ^T` works on pointers too: `p.heal(5)`.

Choices made (open to change):
- `p^` for the value, as in Odin, matching the `^T` type.
- `&x` gives a pointer to a variable, a field or a list item, so a
  function can change it: `bump(&count)`, `move(&player, 5)`,
  `var b = &bytes[2]`. As in C, the pointer must not be used after the
  variable is gone (its function has returned, or the list has grown
  or shrunk). The compiler catches a pointer to a list item, kept in a
  variable or a field, used after that list may have grown, also by a
  function the list was handed to (or a function that grows a global
  list). A pointer handed to another function is followed into it: if
  that function can grow the list and then uses the pointer, the call
  is an error too.
  `&` cannot point at a map's value.
- `extern` functions take pointers too: C gets the address, as for a
  `void*` or `uint8_t*` parameter.
- The nil check costs one test per use. A method's `self` is checked
  once at the call instead, so methods stay as fast as before.

## Enums and match

`match` must cover every case, or it is a compile error.
`else` covers the rest on purpose.

```
State :: enum { Idle, Walk, Jump }

var s = State.Idle

match s {
    .Idle => print("idle")
    .Walk => print("walking")
    .Jump => print("jumping")
}

match s {
    .Jump => print("jumping")
    else => print("on the ground")
}
```

`.Walk` works wherever the enum is already known: in a `match` on
it, after `==`, when assigning, and for typed variables, fields and
arguments. Elsewhere, write `State.Walk`.

An arm can list several cases (`.Idle, .Walk => ...`) and can be one
statement or a `{ }` block. `match` also works on `int` (it needs
`else`) and `bool`.

### Enums with values

A member of an enum can carry values of its own (a tagged union, like
Rust's enums or C++'s `std::variant`):

```
Shape :: enum {
    Circle(radius: f64)
    Rect(w: f64, h: f64)
    Empty
}

var s = Shape.Circle(2.0)
var t: Shape = .Rect(3.0, 4.0)     // the enum's name can be left out when known
print(s)                           // Circle(2)

area :: fn(s: Shape) -> f64 {
    match s {
        .Circle(r) => PI * r * r   // r is the radius
        .Rect(w, h) => w * h
        .Empty => 0.0
    }
}
```

Rules:
- `match` takes the values out by position; `_` skips one.
- An arm that takes out values has one case (no `.A(x), .B(y) =>`).
- The value being matched must be a variable (or a field), not a call.
- The values can only be read through `match`.
- It takes the space of its biggest member, plus 8 bytes for the tag.

### `match` as a value

Each arm gives one value. The same rules hold: every case must be
covered, or there must be an `else`.

```
var step = match dir {
    .Left => -1
    .Right => 1
    .Up, .Down => 0
}
var label = match n { 1 => "one", 2 => "two", else => "many" }
```

A `match` at the end of a function gives the function's result, and
then its arms can be whole blocks.

## Games

Built in, for little console games. See `examples/catch.smd`.

```
main :: fn() {
    hide_cursor()
    var x = 10
    while frame(30) {             // 30 frames a second; Escape ends it
        if key_down("left") {
            x -= 1
        }
        clear()
        color("yellow")
        draw(x, 5, "@")           // column, row, then any value
        draw(0, 0, "frame {frame_count()}, took {frame_ms()} ms")
    }
}
```

| Function | What it does |
|---|---|
| `frame(fps) -> bool` | Shows what was drawn, waits until the next frame is due, and returns false once Escape is pressed. |
| `frame_ms()` | How long the last frame took, in milliseconds (for moving things at a steady speed). |
| `frame_count()` | How many frames have started. |
| `time_ms()` | Milliseconds since the program started. |
| `sleep(ms)` | Wait. |
| `key_down("left")` | True while the key is held down. |
| `key_pressed("space")` | True once each time the key goes down. |
| `random(lo, hi)` | A random int from lo to hi, both included. |
| `clear()` | Clear the screen. |
| `draw(x, y, value)` | Write a value (or a `"{...}"` string) at column x, row y. (0, 0) is the top left. |
| `cursor(x, y)` | Move the cursor. |
| `write(value)` | Write with no new line. |
| `color("red")`, `background("blue")` | Colors: black, red, green, yellow, blue, magenta, cyan, white, gray, `bright_` + a color, and `reset`. |
| `hide_cursor()`, `show_cursor()` | |
| `exit(code)` | End the program now. |

Key names: a letter or digit (`"a"`, `"7"`), `left`, `right`, `up`,
`down`, `space`, `enter`, `escape`, `tab`, `backspace`, `shift`,
`ctrl`, `alt`, `f1` to `f12`. Key and color names must be written in
quotes in the call, so a typo is caught by the compiler.

Choices made (easy to change):
- `frame` returns false when Escape is pressed, so the simplest game
  loop can always be closed.
- Keys are read with Windows' `GetAsyncKeyState`, which sees keys
  even when another window has focus.
- Drawing uses terminal codes, which work in Windows Terminal, the
  VS Code terminal and (after the program turns them on) the old
  console. Colors reset and the cursor comes back when the program
  ends.
- `frame_ms()` is whole milliseconds; `delta_time()` gives the same
  as an f64 in seconds.
- `print` writes its line at once; `write` and `draw` collect output
  until the next `print`, `frame`, `sleep` or the end of the program,
  so a frame appears all at once without flicker.

## Threads: using every core

```
var t = thread(fn() {
    load_level()                   // runs at the same time as the rest
})
draw_loading_screen()
t.wait()                           // until load_level is done

// The easy way for games: split a loop over all the cores.
parallel_for(balls.len, fn(i: int) {
    balls[i].step(dt)
})

var l = new_lock()                 // one thread at a time
l.lock()
score += 1
l.unlock()

print(cores())                     // how many threads run at once (12 on a Ryzen 5 5500)
```

Rules:
- A thread runs a `fn()` with no parameters; it can use the variables
  around it (they are copied, so pass lists or maps to share results).
- Threads may change **different items** of the same list freely. Two
  threads changing the **same** thing (a variable, an item, or adding to
  a list) need a lock around it.
- `print`, `write` and building `"{...}"` strings are safe on any
  thread: each print comes out whole.
- `parallel_for(count, body)` calls `body(i)` for every `i` in `0..count`,
  split over the cores, and returns when all are done. Each item should
  not depend on the others.
- `random()`, the frame timer and the profiler are not made for threads
  yet; use them on the main thread.
- Waiting for a thread inside a `print(...)` (or a `"{...}"` string) can
  hang the program: finish the work first, then print.

## Fast loops (speed build)

`smolder --speed` (and `--native`) make plain loops over lists about as
fast as C, with nothing special to write:

- In an innermost `for i in a..b` loop, `list[i]` and `list[base + i]`
  are checked against the list's length once, before the loop, not on
  every pass. If an end is outside, the loop runs as usual and stops at
  the bad index.
- If such a loop writes to one of its lists, the program checks once
  that its lists are all different lists. Different lists never share
  items, so the loop then runs as vector code (several items at once).
  Two names for the same list still work: that loop just runs one item
  at a time.
- `[]f32` lists do twice as many items at once as `[]f64` ones.
- `--native` uses every instruction this processor has (AVX2 on most);
  such a program may not run on an older processor. The answers are the
  same as without it.

## Profiling: where does the time go?

Press the Profile button (the pulse icon next to Run, or Ctrl+F5) in
VS Code, or run `smolder run --profile game.smd`. The program runs as
usual; when it ends:

- each function's line shows `33.1 ms self (88.5%) · 33.1 ms total ·
  200 calls`, and the three slowest are highlighted,
- the Output panel ("Smolder Profile") lists every function, slowest
  first,
- on the command line, the slowest dozen are printed.

*self* is time in the function itself; *total* includes what it calls
(counted once for recursive functions). Calls into DLLs are timed on
their own, so in a raylib game you can see how much is drawing and how
much is `end_drawing` waiting for the next frame. Built-in functions
like `sin` and `split` are listed too.

How it works: with `--profile`, the compiler adds a few instructions
at the start and end of each function that read the CPU's tick
counter. Normal builds have none of this. The timing itself adds a
little to very small functions that are called millions of times.
Results are written to `game.profile` next to the program; editing a
file removes its timings, and "Smolder: Clear Profile" removes them all.

## defer

Runs when the current block ends, also through `return`, `break` and
`continue`. Several defers run last first. A deferred statement cannot
itself return, break or continue.

```
var hits: []int
defer free(hits)
```

## Modules

One file is one module. `name :: import "path"` gives the file's
names under `name.`:

```
shapes :: import "lib/shapes"      // lib/shapes.smd next to this file

main :: fn() {
    var r = shapes.Rect{ w = 3, h = 4 }     // types
    var big: shapes.Rect = shapes.unit(5)   // functions
    print(shapes.SIDES, shapes.Kind.Wide)   // constants, enums
    shapes.made += 1                        // globals
}
```

Rules:
- The file is looked for next to the file that imports it, then in a
  `lib` folder next to `smolder.exe`. `.smd` can be left out.
- Names starting with `_` are private to their file.
- A file imported by several files is loaded once. Files may import
  each other.
- An imported file's globals are set up before the globals of the
  file that imports it.
- An imported file may have its own `main`; only the main of the file
  you compile runs.
- Methods come with their type: `r.area()` works on an imported `Rect`.

## Calling Windows DLLs

Any function in any DLL can be called. The compiler adds it to the
.exe's import table, so no linker or .lib files are needed.

```
beep :: extern "kernel32.dll" "Beep" fn(freq: u32, ms: u32) -> bool
message_box :: extern "user32.dll" "MessageBoxA" fn(window: u64, text: str, title: str, kind: u32) -> i32

main :: fn() {
    beep(440, 200)
    message_box(0, "Hello from Smolder", "Smolder", 0)
}
```

`name :: extern "file.dll" "Symbol" fn(...) -> T`. The symbol is the
function's name in the DLL; leave it out when it is the same as `name`.

Types in extern functions are C types. Smolder changes values on the
way in and out:

| C | write | Smolder value |
|---|---|---|
| `int`, `unsigned`, `short`, `char`... | `i32`, `u32`, `i16`, `u8`, `i64`, `u64`... | `int` |
| `float`, `double` | `f32`, `f64` | `f64` |
| `bool` | `bool` | `bool` |
| `const char*` | `str` | `str` (a 0-terminated copy is passed) |
| a struct | an `extern struct` | that struct |
| a pointer to raylib's own data | `u64` | `int` |

`extern struct` lays its fields out exactly as C does, so it can go
to and from C by value:

```
Color :: extern struct {
    r: u8
    g: u8
    b: u8
    a: u8 = 255
}
```

In Smolder code an extern struct works like any struct: fields, literals,
printing, lists.

Rules:
- Calls follow the Windows x64 rules: structs of 1, 2, 4 or 8 bytes in
  a register, bigger ones by the address of a copy, f32 and f64 in SSE
  registers, more than 4 arguments on the stack.
- A pointer (`^T`, `&x`) goes to C as its address. Behind a `^u32` is a
  whole 8-byte slot, so when C fills in a 4-byte value, give it an
  `extern struct` that holds one (`ids: ^Ids`, with
  `Ids :: extern struct { id: u32 }`).
- A DLL that is in the `lib` folder next to `smolder.exe` is copied next
  to the .exe when you build, where Windows looks for it.
- Not yet: C functions with a variable number of arguments (like printf).

### C functions as values: `extern fn`

`extern fn(...) -> T` is the type of a C function's address, with C
types as in an `extern` function. It works both ways: handing a
Smolder function to C (a callback, like a window procedure), and calling
a C function whose address you have (like the OpenGL 3.3 functions that
`wglGetProcAddress` gives). The parameters may be named, as in C.

```
WndProc :: extern fn(hwnd: u64, msg: u32, wparam: u64, lparam: u64) -> i64

WndClass :: extern struct {
    style: u32
    proc: WndProc                  // a C function in a C struct
    ...
}

window_proc :: fn(hwnd: int, msg: int, wparam: int, lparam: int) -> int {
    if msg == WM_DESTROY {
        quit = true
    }
    return def_proc(hwnd, msg, wparam, lparam)
}

var wc = WndClass{ proc = window_proc, ... }   // Windows calls window_proc

qsort :: extern "msvcrt.dll" fn(base: ^int, count: u64, size: u64, less: extern fn(^int, ^int) -> i32)
qsort(&nums[0], nums.len, 8, fn(a: ^int, b: ^int) { a^ - b^ })
```

`Name :: extern fn(...)` gives the type a name. `Name(address)` makes a
function from an address (an int), and calling it calls C:

```
GenBuffers :: extern fn(n: i32, ids: ^Ids)
BufferData :: extern fn(target: u32, size: i64, data: u64, usage: u32)

var gen_buffers: GenBuffers                     // nil until set
gen_buffers = GenBuffers(wglGetProcAddress("glGenBuffers"))
let buffer_data = BufferData(wglGetProcAddress("glBufferData"))
gen_buffers(1, &ids)
```

Rules:
- Where an `extern fn` type is expected (an argument, a field, a
  variable of that type), a Smolder function's name, or a `fn(...) { }`
  written there, becomes a C function. Its parameters must be the
  Smolder types of the C ones (C's numbers are ints, `f32` and `f64`
  are `f64`; `bool`, `str`, `^T` and `extern fn` stay as they are), and
  so must its result. A result C does not want is dropped.
- It must be a function named or written right there: not a fn value
  kept in a variable, and not one that uses the variables around it (C
  has no room for them). Keep what it needs in globals, or pass a
  pointer through the "user data" argument most C libraries have.
- A `str` from C (`const char*`) is counted up to its 0 byte. Structs
  by value, and `str` results, cannot go through a callback yet; use a
  pointer.
- C must call it on a thread Smolder started: the main one (a window
  procedure is called from inside `DispatchMessageA`, `SendMessageA` and
  the like) or a `thread(...)`. Strings made in it are freed as usual.
- An `extern fn` value is `nil` until it is set, can be compared with
  `==` and `nil`, and `int(f)` gives its address. Calling one that is
  nil stops the program with an error, as for a fn value.
- `extern fn(...)` is not the same type as `fn(...)`: a `fn` value is a
  Smolder function with its copies, which C cannot call.
- See `examples/win32.smd`: a window with its own window procedure.

## raylib: a real window, images, sound

`lib/raylib.smd` wraps raylib 6.2 (`lib/raylib.dll`, zlib license).

```
rl :: import "raylib"

main :: fn() {
    rl.init_window(800, 450, "My game")
    rl.set_target_fps(60)
    var x = 400.0
    while !rl.window_should_close() {
        if rl.is_key_down(rl.KEY_RIGHT) {
            x += 300 * rl.get_frame_time()
        }
        rl.begin_drawing()
        rl.clear_background(rl.BLACK)
        rl.draw_circle(int(x), 225, 20, rl.GOLD)
        rl.draw_text("Hello", 10, 10, 20, rl.WHITE)
        rl.end_drawing()
    }
    rl.close_window()
}
```

- Names are raylib's in Smolder style: `DrawCircle` is `rl.draw_circle`.
  See `lib/raylib.smd` for the full list: window, drawing, text, images
  (`load_texture`, `draw_texture`...), sound and music, keys and mouse,
  collisions, 2D camera.
- Colors: `rl.RED`, `rl.SKYBLUE`... or `rl.rgb(r, g, b)`. Keys:
  `rl.KEY_LEFT`, `rl.KEY_SPACE`..., letters are `'A'` to `'Z'`.
- Build with `--window` (`smolder --window game.smd`) so no console window
  opens next to the game.
- See `examples/window.smd`, and `examples/breakout.smd` for a whole
  game (P turns on an autopilot that plays it).

## Memory

Lists, maps and `new` values are freed by you. Strings made at run time
are freed for you.

- Lists get their memory from Windows and grow by doubling.
  `free(list)` gives it back; the list is then empty but still usable.
  `defer free(list)` frees it at the end of the block.
- A string made at run time (`"{...}"`, `+`, `read_file`, `input`...)
  is freed once nothing uses it, so a program can make strings for
  hours and stay the same size. Strings come in 64 KB blocks; after
  every 8 MB of new ones (or twice what is in use, if more), a block
  that no variable, list, map, struct or fn copy points into is given
  back. A program that never makes strings has none of this.
- With threads, strings are still freed: the thread that frees pauses
  the others for a moment and looks through their registers and stacks
  too. Making strings from many threads at once is a little slower,
  since they take turns getting new memory.
- Printing, `write` and `draw` with `"{...}"` use no memory at all.
  Joining onto the string made just before (`s = s + "x"` in a loop)
  goes on in place, so it is quick and uses little memory.
- `new(T)` makes a single value on the heap; `free(p)` gives it back
  (see "Pointers").

Choice made: the plan was a `temp`
allocator cleared every frame for `"{...}"` strings. That would make a
string kept across frames (a title made before the game loop, a
message shown for a while) quietly turn into garbage. Instead strings
are freed when nothing points to them any more: nothing to write, and
a kept string is always safe. Looking for what is still used takes a
moment only after many megabytes of new strings, and making strings is
as quick as before (quicker in the speed build).

To test the freeing, `smolder --gc-test` frees after every few strings
made, and `tests\run.bat --gc-test` runs every test that way.
