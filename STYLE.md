# How the Smolder code is written

Smolder is one C++ file that turns `.smd` into a working `.exe`. It
should read like a workshop notebook: tidy, plain, and easy to pick
back up after a week away. These are the house rules.

## Layout

- 4 spaces to indent. No tabs.
- Braces go on their own line, for functions and for blocks.
- Group lines that work together, and put one blank line between groups.
  Not a blank line after every line: a wall of air is as hard to read as
  a wall of text.
- A one-line `if` with no braces is fine when it really is one line.

```cpp
// Jump back to the top of the loop
std::string emitLoop(Loop& loop, Gen& gen)
{
    int start = gen.offset();
    int body = loop.size() * INST_SIZE;
    int jump = start + body - HEADER;

    return "jmp " + std::to_string(jump);
}
```

## Names

- Short and plain: `start`, `body`, `jump`, `emitLoop`, `gen.offset()`.
  If a name needs three words to explain itself, the code around it
  probably needs a comment instead.
- Functions and variables in camelCase: `addSlot`, `forRange`.
- Constants and enum values in caps: `INST_SIZE`, `E_CALL`, `K_LIST`.
- Types start with a capital: `Expr`, `Stmt`, `TypeInfo`.
- Names that belong to someone else stay as they are: the C++ library
  (`push_back`, `size_t`), Windows (`HeapAlloc`), the run time's
  `smd_...` functions, and anything Smolder users type, such as
  `parallel_for` or `read_file`.

## Math

One step per line, each with a name. Then a slip shows up in one place
and not in the middle of a long line.

```cpp
int row = y * WIDTH;
int at = (row + x) * 4;
```

Where the math gets tricky, a short comment walks through it in
everyday words:

```cpp
// Round up to the next multiple of 16: add 15, then clear the low four bits.
int size = (need + 15) & ~15;
```

## Comments

- Only where they help: why something is done, or what a block is for.
  `i += 1` doesn't need a comment.
- Plain words, like explaining it to a friend at the bench.
- Say what the code does now. A comment is not a diary: no "fixed",
  "used to", or notes about who asked for what.

## Before a commit

- `build.bat`, then `tests\run.bat` and `powershell -File tests\run_speed.ps1`.
  Every test passes, or it doesn't go in.
