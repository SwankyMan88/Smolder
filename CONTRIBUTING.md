# Contributing to Smolder

Thanks for helping! Smolder is a community project: anyone can propose
a change, and every change is reviewed by the maintainer before it is
merged.

## Ways to help

- **Report a bug.** Open an issue with the smallest `.smd` file that
  shows it, what you expected, and what happened.
- **Suggest a feature.** Open an issue first. Smolder's syntax is
  chosen carefully, so we agree on how it looks before anyone writes
  code. [docs/CPP_COMPARISON.md](docs/CPP_COMPARISON.md) lists ideas.
- **Write examples, games and docs.** Always welcome.
- **Work on the compiler.** Pick an issue labeled
  `good first issue` or `help wanted`, and say you're on it.

## Making a change

1. Fork the repository and make a branch: `git checkout -b fix-slice-bug`.
2. Build and test:
   ```
   build.bat
   tests\run.bat
   ```
   All tests must pass.
3. Add a test for your change: `tests\name.smd` and the output it
   should give in `tests\name.out` (stdout, then `exit N`). If it reads
   input, put that in `tests\name.in`; if it should stop with an error,
   put the error text in `tests\name.err`. A program that must *not*
   compile goes in `tests\fail\`, with the compiler's error in its
   `.err` file. Run `powershell -File tests\run_speed.ps1` too, for the
   speed build.
4. Update [SYNTAX.md](SYNTAX.md) if the language changes.
5. Open a pull request and fill in the template.

GitHub runs the build and tests on every pull request.

## Code style

The compiler is one file, `smolder.cpp`, and it should stay that way.

The full house rules, with examples, are in [STYLE.md](STYLE.md). In short:

- 4 spaces, no tabs. Braces on their own lines.
- Short, simple camelCase names; constants in caps.
- Plain comments that say *why*.
- Readable lines (about 100 characters at most).
- No new dependencies: the compiler builds with just a C++20 compiler.
- Keep it fast: compile speed and `.exe` size are features. Say in the
  pull request if your change affects either.

## What gets merged

A change is more likely to be merged when it:

- does one thing,
- comes with a test,
- keeps hello world at 1 KB and builds fast,
- keeps Smolder easy to read.

The maintainer may ask for changes, or decline a change that doesn't fit
the language. That's never personal.

## Conduct

Be kind and patient. See [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## License

By contributing, you agree that your work is released under the
project's [MIT license](LICENSE).
