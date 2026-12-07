#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build/release}"
COMPILER="${COMPILER:-${BUILD_DIR}/c0c}"
OUT_DIR="${1:-${REPO_ROOT}/submission_samples}"

if [[ ! -x "$COMPILER" ]]; then
    echo "Error: Compiler binary not found at $COMPILER. Run 'make release' first." >&2
    exit 1
fi

mkdir -p "$OUT_DIR"/{symtab,diagnostics,tac,llvm,asm,bin,e2e_results}

echo "=== Exporting symbol table dumps ==="
for file in \
    "${REPO_ROOT}/tests/valid/08_typecheck.c0" \
    "${REPO_ROOT}/tests/e2e/arithmetic_control.c0" \
    "${REPO_ROOT}/tests/e2e/aggregates_callbacks.c0" \
    "${REPO_ROOT}/tests/e2e/stdlib.c0"; do
    base="$(basename "$file" .c0)"
    timeout 10s "$COMPILER" --dump-symtab "$file" > "${OUT_DIR}/symtab/${base}.symtab.txt"
done

echo "=== Exporting multi-error diagnostics ==="
for file in \
    "${REPO_ROOT}/tests/invalid/02_syntax_multi_line.c0" \
    "${REPO_ROOT}/tests/invalid/09_typecheck_mismatch.c0" \
    "${REPO_ROOT}/tests/invalid/32_uninit_partial_if.c0"; do
    base="$(basename "$file" .c0)"
    timeout 10s "$COMPILER" "$file" > /dev/null 2> "${OUT_DIR}/diagnostics/${base}.stderr.txt" || true
done

echo "=== Exporting TAC, LLVM IR, and x86-64 assembly ==="
SAMPLES=(
    "opt_const_fold"
    "arithmetic_control"
    "aggregates_callbacks"
    "stdlib"
)

for base in "${SAMPLES[@]}"; do
    src="${REPO_ROOT}/tests/e2e/${base}.c0"
    timeout 10s "$COMPILER" --emit-tac "$src" > "${OUT_DIR}/tac/${base}.tac"
    timeout 10s "$COMPILER" --emit-tac --opt --dump-opt-stats "$src" \
        > "${OUT_DIR}/tac/${base}.opt.tac" \
        2> "${OUT_DIR}/tac/${base}.opt.stats.txt"

    timeout 10s "$COMPILER" --emit-llvm "$src" > "${OUT_DIR}/llvm/${base}.ll"
    timeout 10s "$COMPILER" --emit-llvm --opt "$src" > "${OUT_DIR}/llvm/${base}.opt.ll"
    timeout 10s opt -passes=verify -disable-output "${OUT_DIR}/llvm/${base}.ll"
    timeout 10s opt -passes=verify -disable-output "${OUT_DIR}/llvm/${base}.opt.ll"

    timeout 10s "$COMPILER" --emit-asm --opt "$src" -o "${OUT_DIR}/asm/${base}.s"
done

echo "=== Running E2E fixtures and saving actual outputs ==="
{
    printf "%-24s | %-10s | %-10s | %s\n" "Fixture" "Expected" "Actual" "Result"
    printf "%-24s-+-%-10s-+-%-10s-+-%s\n" "------------------------" "----------" "----------" "------"
    for src in "${REPO_ROOT}"/tests/e2e/*.c0; do
        base="$(basename "$src" .c0)"
        exp_out="${src%.c0}.stdout"
        exp_exit="$(tr -d '[:space:]' < "${src%.c0}.exit")"
        bin_path="${OUT_DIR}/bin/${base}"
        act_out="${OUT_DIR}/e2e_results/${base}.actual.stdout"
        act_err="${OUT_DIR}/e2e_results/${base}.actual.stderr"

        timeout 15s "$COMPILER" --opt "$src" -o "$bin_path"
        set +e
        timeout 5s "$bin_path" > "$act_out" 2> "$act_err"
        act_exit=$?
        set -e
        printf "%s\n" "$act_exit" > "${OUT_DIR}/e2e_results/${base}.actual.exit"

        if [[ "$act_exit" -eq "$exp_exit" ]] && diff -q "$exp_out" "$act_out" > /dev/null 2>&1; then
            status="PASS"
        else
            status="FAIL"
        fi
        printf "%-24s | exit=%-5s | exit=%-5s | %s\n" "$base" "$exp_exit" "$act_exit" "$status"
    done
} | tee "${OUT_DIR}/e2e_results/summary.txt"

echo "=== Capturing full test suite log ==="
(
    cd "$REPO_ROOT"
    BUILD_DIR="$BUILD_DIR" COMPILER="$COMPILER" ./tests/test_compiler.sh
) | sed 's/\x1b\[[0-9;]*m//g' > "${OUT_DIR}/test_suite_log.txt"

echo "Done! Samples written cleanly to ${OUT_DIR}"
