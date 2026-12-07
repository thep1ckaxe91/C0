#!/usr/bin/env bash
set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build}"
COMPILER="${COMPILER:-${BUILD_DIR}/c0c}"

RED='\033[0;31m'
GREEN='\033[0;32m'
BLUE='\033[0;34m'
NC='\033[0m'

if [[ ! -x "$COMPILER" ]]; then
    echo -e "${RED}ERROR: Compiler binary not found at $COMPILER${NC}"
    exit 1
fi

TMP_DIR="$(mktemp -d /tmp/c0c_e2e_XXXXXX)"
cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT

TOTAL=0
PASSED=0
FAILED=0

echo -e "${BLUE}=== [E2E Stage 1] Verifying LLVM IR with opt -passes=verify ===${NC}"
for file in "${REPO_ROOT}"/tests/valid/*.c0 "${REPO_ROOT}"/tests/e2e/*.c0; do
    [[ -e "$file" ]] || continue
    rel_name="${file#${REPO_ROOT}/}"
    for mode in "unopt" "opt"; do
        TOTAL=$((TOTAL + 1))
        if [[ "$mode" == "opt" ]]; then
            ll_cmd=("$COMPILER" --emit-llvm --opt "$file")
        else
            ll_cmd=("$COMPILER" --emit-llvm "$file")
        fi
        if timeout 10s "${ll_cmd[@]}" > "${TMP_DIR}/mod.ll" 2> "${TMP_DIR}/err.log" && \
           timeout 10s opt -passes=verify -disable-output "${TMP_DIR}/mod.ll" 2>> "${TMP_DIR}/err.log"; then
            PASSED=$((PASSED + 1))
        else
            echo -e "  ${RED}[FAIL]${NC} LLVM verify ($mode) failed on $rel_name"
            cat "${TMP_DIR}/err.log"
            FAILED=$((FAILED + 1))
        fi
    done
done
echo -e "  [PASS/CHECK] Completed LLVM verify sweep"

echo -e "\n${BLUE}=== [E2E Stage 2] Verifying Native Assembly (--emit-asm) ===${NC}"
TOTAL=$((TOTAL + 1))
if timeout 10s "$COMPILER" --emit-asm --opt "${REPO_ROOT}/tests/e2e/arithmetic_control.c0" -o "${TMP_DIR}/arith.s" && \
   [[ -s "${TMP_DIR}/arith.s" ]] && grep -q "c0_main" "${TMP_DIR}/arith.s"; then
    echo -e "  [PASS] --emit-asm produced valid assembly containing c0_main"
    PASSED=$((PASSED + 1))
else
    echo -e "  ${RED}[FAIL]${NC} --emit-asm failed"
    FAILED=$((FAILED + 1))
fi

echo -e "\n${BLUE}=== [E2E Stage 3] Compiling & Executing E2E Fixtures (Unoptimized vs --opt) ===${NC}"
for c0_file in "${REPO_ROOT}"/tests/e2e/*.c0; do
    [[ -e "$c0_file" ]] || continue
    base="$(basename "$c0_file" .c0)"
    exp_out="${c0_file%.c0}.stdout"
    exp_exit_file="${c0_file%.c0}.exit"
    exp_exit="$(tr -d '[:space:]' < "$exp_exit_file")"

    for mode in "unopt" "opt"; do
        TOTAL=$((TOTAL + 1))
        bin_path="${TMP_DIR}/${base}_${mode}"
        actual_out="${TMP_DIR}/${base}_${mode}.out"

        if [[ "$mode" == "opt" ]]; then
            timeout 15s "$COMPILER" --opt "$c0_file" -o "$bin_path" 2> "${TMP_DIR}/link.err"
        else
            timeout 15s "$COMPILER" "$c0_file" -o "$bin_path" 2> "${TMP_DIR}/link.err"
        fi
        link_rc=$?

        if [[ $link_rc -ne 0 || ! -x "$bin_path" ]]; then
            echo -e "  ${RED}[FAIL]${NC} $base ($mode): compile/link failed"
            cat "${TMP_DIR}/link.err"
            FAILED=$((FAILED + 1))
            continue
        fi

        timeout 5s "$bin_path" > "$actual_out" 2> "${TMP_DIR}/run.err"
        run_rc=$?

        if [[ "$run_rc" -eq "$exp_exit" ]] && diff -u "$exp_out" "$actual_out" > "${TMP_DIR}/diff.log"; then
            echo -e "  [PASS] $base ($mode) -> exit=$run_rc"
            PASSED=$((PASSED + 1))
        else
            echo -e "  ${RED}[FAIL]${NC} $base ($mode): expected exit=$exp_exit, got exit=$run_rc"
            cat "${TMP_DIR}/diff.log"
            cat "${TMP_DIR}/run.err"
            FAILED=$((FAILED + 1))
        fi
    done
done

echo -e "\n${BLUE}=== [E2E Stage 4] Verifying TAC Optimizer Reduction on opt_const_fold.c0 ===${NC}"
TOTAL=$((TOTAL + 1))
timeout 5s "$COMPILER" --emit-tac "${REPO_ROOT}/tests/e2e/opt_const_fold.c0" > "${TMP_DIR}/unopt.tac"
timeout 5s "$COMPILER" --emit-tac --opt "${REPO_ROOT}/tests/e2e/opt_const_fold.c0" > "${TMP_DIR}/opt.tac"
unopt_lines=$(wc -l < "${TMP_DIR}/unopt.tac")
opt_lines=$(wc -l < "${TMP_DIR}/opt.tac")
if [[ $opt_lines -lt $unopt_lines ]] && ! grep -q "999" "${TMP_DIR}/opt.tac"; then
    echo -e "  [PASS] opt_const_fold.c0 TAC reduced ($unopt_lines -> $opt_lines lines, dead branch eliminated)"
    PASSED=$((PASSED + 1))
else
    echo -e "  ${RED}[FAIL]${NC} TAC optimization check failed ($unopt_lines -> $opt_lines lines)"
    FAILED=$((FAILED + 1))
fi

echo -e "\n${BLUE}=== E2E Summary ===${NC}"
echo -e "Total:  $TOTAL"
echo -e "Passed: ${GREEN}$PASSED${NC}"
echo -e "Failed: ${RED}$FAILED${NC}"

if [[ $FAILED -eq 0 ]]; then
    exit 0
else
    exit 1
fi
