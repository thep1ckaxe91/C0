# End-to-end fixtures

Each fixture consists of a complete C0 program named `<name>.c0`, its exact
runtime standard output in `<name>.stdout`, and its expected operating-system
exit code in `<name>.exit`. The runtime prints the integer returned by `main()`
followed by a newline after the program's own output, so that line is included
in every `.stdout` file. Normal programs use exit code `0`; runtime failures
use exit code `1`.

These fixtures cover language expressions and control flow, allocations and
aggregates, function pointers and lambdas, standard libraries, an optimization
comparison input, and runtime failures. `opt_const_fold.c0` is intended to be
compiled both with and without optimization when an optimizing backend is
available.

The current `c0c` command-line tool only parses and typechecks C0. Run the
frontend acceptance check from the repository root with:

```sh
for file in tests/e2e/*.c0; do ./build/debug/c0c "$file" || exit 1; done
```
