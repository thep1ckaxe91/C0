# C0

A high-performance C0 compiler written in C++20 targeting native x86-64 binaries via Three-Address Code (TAC) and LLVM IR.

### Architecture

```text
source.c0
  └─> Flex / Bison + Arena AST + Local #use Expansion
        └─> TypeChecker (SemType flyweights + DefiniteInitChecker)
              └─> TAC Lowering (Dragon-Book Quadruples: --emit-tac)
                    └─> TAC Optimizer (--opt: folding, algebraic, copy/const prop, CFG/DCE)
                          └─> LLVM 23 IR Emitter (--emit-llvm -> llc --emit-asm / clang + c0_runtime.c)
```

### Build & Test

```bash
make debug     # Build with ASan/UBSan and run unit + frontend + LLVM verify + E2E tests
make release   # Build with -O3 -march=native and run full test suite
```

### Usage

```bash
# Frontend parse + typecheck + symbol table dump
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
