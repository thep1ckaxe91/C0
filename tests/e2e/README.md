# End-to-end fixtures

Each fixture consists of a complete C0 program named `<name>.c0`, its exact
runtime standard output in `<name>.stdout`, and its expected operating-system
exit code in `<name>.exit`. The runtime prints the integer returned by `main()`
followed by a newline after the program's own output, so that line is included
in every `.stdout` file. Normal programs use exit code `0`; runtime failures
use exit code `1`.

These fixtures cover language expressions and control flow, allocations and
aggregates, function pointers and lambdas, standard libraries, an optimization
comparison input, and runtime failures (`assert`, `error`, division by zero,
null pointer dereference, negative index, and out-of-bounds access).

Run the full E2E verification harness (LLVM `opt -passes=verify`, `--emit-asm`,
and native execution comparing both unoptimized and `--opt` builds against
`.stdout`/`.exit`) from the repository root with:

```sh
make e2e
```
