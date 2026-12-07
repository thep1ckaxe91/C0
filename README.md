# C0 Compiler

A C++20 compiler for the CMU **C0 / C1** language targeting native x86-64 binaries via Three-Address Code (TAC) and LLVM IR (`llvm-23` opaque-pointer format), linked with a C11 runtime library.

### Architecture

```text
source.c0
  └─> Flex / Bison + Arena AST + Local #use Expansion
        └─> TypeChecker (SemType flyweights + DefiniteInitChecker + --dump-symtab)
              └─> TAC Lowering (Dragon-Book Quadruples: --emit-tac)
                    └─> TAC Optimizer (--opt: folding, algebraic, copy/const prop, CFG/DCE)
                          └─> LLVM 23 IR Emitter (--emit-llvm -> llc --emit-asm / clang + c0_runtime.c)
```

### Repository Layout

- `include/c0/`, `src/ast/`, `src/memory/`, `src/parser/` — Arena allocator, `SymbolTable`, Flex lexer, Bison parser, recursive `#use` preprocessor
- `include/c0/typecheck/`, `src/typecheck/` — `TypeContext` flyweight types, `TypeChecker`, `--dump-symtab`, bitmask `DefiniteInitChecker`
- `include/c0/ir/`, `src/ir/` — Dragon-Book TAC Quadruples (`tac.h`), AST-to-TAC lowering (`tac_gen.cpp`), fixed-point optimizer (`tac_opt.cpp`), textual dumper (`tac_printer.cpp`)
- `include/c0/codegen/`, `src/codegen/` — Textual LLVM 23 IR emitter (`llvm_emitter.cpp`)
- `runtime/` — C11 runtime primitives, trap guards, and all 8 C0 standard libraries (`c0_runtime.h`, `c0_runtime.c`)
- `tests/` — Unit tests (`test_arena`, `test_runtime`, `test_semantics`, `test_tac`), 21 valid / 55 invalid frontend tests, and 10 end-to-end compile-and-run fixtures (`tests/e2e/`)

### Prerequisites

Required tools: `cmake` (>= 3.16), `ninja`, `flex` (>= 2.6), `bison` (>= 3.0), a C++20 compiler, plus LLVM/Clang tools (`clang`, `llc`, `opt`):

```bash
# Arch Linux / EndeavourOS
sudo pacman -S cmake ninja flex bison clang llvm

# Ubuntu / Debian
sudo apt install cmake ninja-build flex bison clang llvm
```

### Build & Test

```bash
make debug          # Build with ASan/UBSan and run unit, frontend, LLVM verify, and E2E tests
make release        # Build with -O3 -march=native and run full test suite
make e2e            # Run E2E LLVM IR verification + compile-and-execute suite under debug build
make clean          # Remove build/ and perf_data/ directories
```

### Usage

```bash
# Default compilation: emits test.tac, test.ll, test.log (JSON), and native binary test
./build/release/c0c tests/e2e/arithmetic_control.c0

# Parse + typecheck only, without default output files
./build/release/c0c --no-emit tests/valid/08_typecheck.c0

# Dump AST or Symbol Table
./build/release/c0c --dump-ast tests/valid/08_typecheck.c0
./build/release/c0c --dump-symtab tests/e2e/arithmetic_control.c0

# Emit unoptimized vs optimized Three-Address Code (TAC)
./build/release/c0c --emit-tac tests/e2e/opt_const_fold.c0
./build/release/c0c --emit-tac --opt --dump-opt-stats tests/e2e/opt_const_fold.c0

# Emit LLVM IR and verify with LLVM opt
./build/release/c0c --emit-llvm --opt tests/e2e/aggregates_callbacks.c0 | opt -passes=verify -disable-output

# Emit x86-64 assembly (.s) or compile directly to a native executable
./build/release/c0c --emit-asm --opt tests/e2e/arithmetic_control.c0 -o arith.s
./build/release/c0c --opt tests/e2e/stdlib.c0 -o stdlib_bin && ./stdlib_bin
```

### CLI Options

| Flag | Description |
| --- | --- |
| `--dump-ast` | Print decorated AST after parse and typecheck |
| `--dump-symtab` | Print global and per-function local symbol table (`slot_id`, type, `decl_loc`) |
| `--emit-tac` | Emit Dragon-Book TAC quadruples to stdout or `-o <path>` |
| `--emit-llvm` | Emit LLVM 23 IR (`.ll`) to stdout or `-o <path>` |
| `--emit-asm` | Compile LLVM IR via `llc` to x86-64 assembly (`.s`) |
| `--no-emit` | Parse and typecheck only; write no output or log files |
| `--opt` | Run fixed-point TAC optimizer passes prior to TAC/LLVM emission |
| `--dump-opt-stats` | Print TAC optimization counters to stderr |
| `-o <path>` | Write output file for `--emit-*`, or link ELF executable with `runtime/c0_runtime.c` |
| `--runtime <path>` | Override default `runtime/` directory or `c0_runtime.c` file when linking |
| `--benchmark <N>` | Run parsing and typechecking `N` times in-process for profiling |
