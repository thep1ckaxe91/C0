#!/usr/bin/env bash
set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build}"
COMPILER="${COMPILER:-${BUILD_DIR}/c0c}"

# Color constants
RED='\033[0;31m'
GREEN='\033[0;32m'
BLUE='\033[0;34m'
NC='\033[0m' # No Color

echo -e "${BLUE}=== C0 Compiler Test Suite ===${NC}"

# Ensure binary is built
if [[ ! -x "$COMPILER" ]]; then
    echo "Compiler binary not found at $COMPILER, building..."
    timeout 60 cmake -B "$BUILD_DIR" -G Ninja
    timeout 60 cmake --build "$BUILD_DIR"
fi

if [[ ! -x "$COMPILER" ]]; then
    echo -e "${RED}ERROR: Failed to produce compiler binary.${NC}"
    exit 1
fi

TOTAL=0
PASSED=0
FAILED=0

# 0. Test Custom Arena Allocator
if [[ -x "${BUILD_DIR}/test_arena" ]]; then
    echo -e "\n${BLUE}[Phase 0] Testing Custom Arena Allocator & Semantic Infrastructure...${NC}"
    TOTAL=$((TOTAL + 1))
    if timeout 5s "${BUILD_DIR}/test_arena" > /dev/null 2>&1; then
        echo -e "  [PASS] Arena Allocator unit tests"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} Arena Allocator unit tests failed"
        FAILED=$((FAILED + 1))
    fi
fi

if [[ -x "${BUILD_DIR}/test_runtime" ]]; then
    TOTAL=$((TOTAL + 1))
    if timeout 5s "${BUILD_DIR}/test_runtime" > /dev/null 2>&1; then
        echo -e "  [PASS] C0 Runtime unit tests"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} C0 Runtime unit tests failed"
        FAILED=$((FAILED + 1))
    fi
fi

if [[ -x "${BUILD_DIR}/test_semantics" ]]; then
    TOTAL=$((TOTAL + 1))
    if timeout 5s "${BUILD_DIR}/test_semantics" > /dev/null 2>&1; then
        echo -e "  [PASS] Semantic Infrastructure & AST Decoration unit tests"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} Semantic Infrastructure unit tests failed"
        FAILED=$((FAILED + 1))
    fi
fi

if [[ -x "${BUILD_DIR}/test_tac" ]]; then
    TOTAL=$((TOTAL + 1))
    if timeout 5s "${BUILD_DIR}/test_tac" > /dev/null 2>&1; then
        echo -e "  [PASS] TAC & LLVM Backend unit tests"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} TAC & LLVM Backend unit tests failed"
        FAILED=$((FAILED + 1))
    fi
fi

# 4. Run Full End-to-End Backend & Native Execution Suite
if [[ -x "${REPO_ROOT}/tests/test_e2e.sh" ]]; then
    echo -e "\n${BLUE}[Phase 4] Running Full E2E LLVM IR + Native Binary Suite...${NC}"
    TOTAL=$((TOTAL + 1))
    if BUILD_DIR="$BUILD_DIR" COMPILER="$COMPILER" "${REPO_ROOT}/tests/test_e2e.sh"; then
        echo -e "  [PASS] End-to-End compile & run suite"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} End-to-End compile & run suite failed"
        FAILED=$((FAILED + 1))
    fi
fi

# 1. Test Valid Snippets (Must exit 0)
echo -e "\n${BLUE}[Phase 1] Testing Valid C0 Programs (Expect Exit Code 0)...${NC}"
for file in "${REPO_ROOT}"/tests/valid/*.c0; do
    [[ -e "$file" ]] || continue
    TOTAL=$((TOTAL + 1))
    test_name="$(basename "$file")"
    
    if timeout 5s "$COMPILER" --no-emit "$file" > /dev/null 2>&1; then
        echo -e "  [PASS] $test_name (Exit code 0)"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} $test_name (Expected exit code 0, got non-zero)"
        FAILED=$((FAILED + 1))
    fi
done

# 2. Test Invalid Snippets (Must exit non-zero)
echo -e "\n${BLUE}[Phase 2] Testing Invalid C0 Programs (Expect Exit Code != 0)...${NC}"
for file in "${REPO_ROOT}"/tests/invalid/*.c0; do
    [[ -e "$file" ]] || continue
    TOTAL=$((TOTAL + 1))
    test_name="$(basename "$file")"
    
    if ! timeout 5s "$COMPILER" --no-emit "$file" > /dev/null 2>&1; then
        echo -e "  [PASS] $test_name (Rejected with non-zero exit code)"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} $test_name (Expected rejection, but parser exited with 0)"
        FAILED=$((FAILED + 1))
    fi
done

# 3. Test Multi-Line Error Recovery Specifically
echo -e "\n${BLUE}[Phase 3] Verifying Multi-Line Syntax Error Recovery...${NC}"
TOTAL=$((TOTAL + 1))
multi_err_file="${REPO_ROOT}/tests/invalid/02_syntax_multi_line.c0"
err_output=$(timeout 5s "$COMPILER" --no-emit "$multi_err_file" 2>&1 || true)
err_count=$(echo "$err_output" | grep -c "error:" || true)

if [[ $err_count -ge 4 ]]; then
    echo -e "  [PASS] Multi-line error recovery: Discovered $err_count distinct syntax errors without aborting."
    PASSED=$((PASSED + 1))
else
    echo -e "  ${RED}[FAIL]${NC} Multi-line error recovery failed: Expected >= 4 errors reported across multiple lines, got $err_count"
    echo "$err_output"
    FAILED=$((FAILED + 1))
fi

# 5. Test Default Output Files and Compilation Logs
echo -e "\n${BLUE}[Phase 5] Verifying Default Mode and JSON Logs...${NC}"
TMP_DIR=$(mktemp -d /tmp/c0c_default_XXXXXX)
cleanup_default() {
    rm -rf "$TMP_DIR"
}
trap cleanup_default EXIT

TOTAL=$((TOTAL + 1))
cp "${REPO_ROOT}/tests/e2e/arithmetic_control.c0" "${TMP_DIR}/sample_ok.c0"
if timeout 15s "$COMPILER" "${TMP_DIR}/sample_ok.c0" > "${TMP_DIR}/sample_ok.compile.out" 2> "${TMP_DIR}/sample_ok.compile.err"; then
    ok_compile=1
else
    ok_compile=0
fi

if [[ $ok_compile -eq 1 ]] &&
   [[ -f "${TMP_DIR}/sample_ok.tac" ]] &&
   [[ -f "${TMP_DIR}/sample_ok.ll" ]] &&
   [[ -f "${TMP_DIR}/sample_ok.log" ]] &&
   [[ -x "${TMP_DIR}/sample_ok" ]] &&
   [[ ! -e "${TMP_DIR}/sample_ok.s" ]] &&
   python3 - "${TMP_DIR}/sample_ok.log" <<'PY'
import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as f:
    log = json.load(f)
assert set(log) == {"source", "status", "errors", "symbols", "tac"}
assert log["source"] == "sample_ok.c0"
assert log["status"] == "success"
assert log["errors"] == []
assert isinstance(log["symbols"], list)
assert isinstance(log["tac"], list)
assert all(isinstance(q, list) and len(q) == 4 for q in log["tac"])
PY
then
    timeout 5s "${TMP_DIR}/sample_ok" > "${TMP_DIR}/sample_ok.out" 2> "${TMP_DIR}/sample_ok.run.err"
    run_rc=$?
    if [[ $run_rc -eq 0 ]] && diff -u "${REPO_ROOT}/tests/e2e/arithmetic_control.stdout" "${TMP_DIR}/sample_ok.out" > "${TMP_DIR}/sample_ok.diff"; then
        echo -e "  [PASS] Default mode produced outputs and valid success log"
        PASSED=$((PASSED + 1))
    else
        echo -e "  ${RED}[FAIL]${NC} Default mode executable output mismatch (exit=$run_rc)"
        cat "${TMP_DIR}/sample_ok.run.err"
        cat "${TMP_DIR}/sample_ok.diff"
        FAILED=$((FAILED + 1))
    fi
else
    echo -e "  ${RED}[FAIL]${NC} Default mode did not produce the required outputs"
    cat "${TMP_DIR}/sample_ok.compile.err"
    FAILED=$((FAILED + 1))
fi

TOTAL=$((TOTAL + 1))
cp "${REPO_ROOT}/tests/invalid/09_typecheck_mismatch.c0" "${TMP_DIR}/sample_sem.c0"
if timeout 15s "$COMPILER" "${TMP_DIR}/sample_sem.c0" > /dev/null 2> "${TMP_DIR}/sample_sem.err"; then
    sem_failed=0
else
    sem_failed=1
fi

if [[ $sem_failed -eq 1 ]] &&
   [[ -f "${TMP_DIR}/sample_sem.log" ]] &&
   [[ ! -e "${TMP_DIR}/sample_sem.tac" ]] &&
   [[ ! -e "${TMP_DIR}/sample_sem.ll" ]] &&
   [[ ! -e "${TMP_DIR}/sample_sem" ]] &&
   python3 - "${TMP_DIR}/sample_sem.log" <<'PY'
import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as f:
    log = json.load(f)
assert set(log) == {"source", "status", "errors", "symbols", "tac"}
assert log["status"] == "failed"
assert log["errors"] and log["errors"][0]["code"] == "SEM"
assert isinstance(log["symbols"], list)
assert log["tac"] is None
PY
then
    echo -e "  [PASS] Semantic failure wrote only JSON log with preserved symbols"
    PASSED=$((PASSED + 1))
else
    echo -e "  ${RED}[FAIL]${NC} Semantic failure partial-output/log validation failed"
    cat "${TMP_DIR}/sample_sem.err"
    FAILED=$((FAILED + 1))
fi

TOTAL=$((TOTAL + 1))
cp "${REPO_ROOT}/tests/invalid/02_syntax_multi_line.c0" "${TMP_DIR}/sample_syn.c0"
if timeout 15s "$COMPILER" "${TMP_DIR}/sample_syn.c0" > /dev/null 2> "${TMP_DIR}/sample_syn.err"; then
    syn_failed=0
else
    syn_failed=1
fi

if [[ $syn_failed -eq 1 ]] &&
   [[ -f "${TMP_DIR}/sample_syn.log" ]] &&
   [[ ! -e "${TMP_DIR}/sample_syn.tac" ]] &&
   [[ ! -e "${TMP_DIR}/sample_syn.ll" ]] &&
   [[ ! -e "${TMP_DIR}/sample_syn" ]] &&
   python3 - "${TMP_DIR}/sample_syn.log" <<'PY'
import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as f:
    log = json.load(f)
assert set(log) == {"source", "status", "errors", "symbols", "tac"}
assert log["status"] == "failed"
assert isinstance(log["errors"], list)
assert len([e for e in log["errors"] if e["code"] == "SYN"]) >= 4
assert log["symbols"] is None
assert log["tac"] is None
PY
then
    echo -e "  [PASS] Syntax failure JSON log has SYN diagnostics only"
    PASSED=$((PASSED + 1))
else
    echo -e "  ${RED}[FAIL]${NC} Syntax failure JSON log validation failed"
    cat "${TMP_DIR}/sample_syn.err"
    FAILED=$((FAILED + 1))
fi

TOTAL=$((TOTAL + 1))
cp "${REPO_ROOT}/tests/e2e/opt_const_fold.c0" "${TMP_DIR}/sample.dotted.c0"
if timeout 15s "$COMPILER" "${TMP_DIR}/sample.dotted.c0" > /dev/null 2> "${TMP_DIR}/sample.dotted.err" &&
   [[ -f "${TMP_DIR}/sample.dotted.tac" ]] &&
   [[ -f "${TMP_DIR}/sample.dotted.ll" ]] &&
   [[ -f "${TMP_DIR}/sample.dotted.log" ]] &&
   [[ -x "${TMP_DIR}/sample.dotted" ]] &&
   python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d["source"]=="sample.dotted.c0" and d["status"]=="success"' "${TMP_DIR}/sample.dotted.log"; then
    echo -e "  [PASS] Dotted input filename preserves full stem in outputs"
    PASSED=$((PASSED + 1))
else
    echo -e "  ${RED}[FAIL]${NC} Dotted input filename output check failed"
    cat "${TMP_DIR}/sample.dotted.err"
    FAILED=$((FAILED + 1))
fi

# Summary
echo -e "\n${BLUE}=== Summary ===${NC}"
echo -e "Total:  $TOTAL"
echo -e "Passed: ${GREEN}$PASSED${NC}"
echo -e "Failed: ${RED}$FAILED${NC}"

if [[ $FAILED -eq 0 ]]; then
    echo -e "\n${GREEN}All tests passed successfully.${NC}"
    exit 0
else
    echo -e "\n${RED}Test suite encountered failures.${NC}"
    exit 1
fi
