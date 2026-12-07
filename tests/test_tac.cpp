#include "c0/codegen/llvm_emitter.h"
#include "c0/driver.h"
#include "c0/ir/tac_gen.h"
#include "c0/ir/tac_opt.h"
#include "c0/ir/tac_printer.h"
#include "c0/typecheck/typechecker.h"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__           \
                << ": " << #cond << "\n";                                      \
      std::abort();                                                            \
    }                                                                          \
  } while (false)

namespace {

c0::TacProgram compile_to_tac(const std::string &code, c0::Driver &driver) {
  CHECK(driver.parse_string(code, "unit.c0"));
  CHECK(!driver.has_errors());
  c0::TypeChecker tc(driver);
  CHECK(driver.ast() != nullptr);
  CHECK(tc.check(*driver.ast()));
  return c0::generate_tac(*driver.ast(), driver.symbols(),
                          driver.type_context());
}

void test_short_circuit_ternary_and_loops() {
  const std::string code = R"(
int main() {
    bool a = false && true;
    bool b = true || false;
    int x = a ? 1 : (b ? 2 : 3);
    for (int i = 0; i < 4; i++) {
        if (i == 2) continue;
        if (i == 3) break;
        x += i;
    }
    return x;
}
)";
  c0::Driver drv;
  const c0::TacProgram tac = compile_to_tac(code, drv);
  CHECK(tac.functions.size() == 1);
  std::ostringstream oss;
  c0::emit_tac(tac, drv.symbols(), oss);
  const std::string dump = oss.str();
  CHECK(dump.find("function main()") != std::string::npos);
  CHECK(dump.find("ifFalse") != std::string::npos);
  CHECK(dump.find("if ") != std::string::npos);
  CHECK(dump.find("goto L") != std::string::npos);
}

void test_compound_assign_single_eval_and_callbacks() {
  const std::string code = R"(
#use <conio>
struct node { int val; };
typedef int fn_t(int x);
int helper(int x) { return x + 1; }
int main() {
    struct node[] arr = alloc_array(struct node, 2);
    int idx = 0;
    arr[idx].val += 5;
    arr[idx].val++;
    fn_t* f = &helper;
    fn_t* g = [](int k) -> int { return k * 2; };
    printint(f(3) + (*g)(4));
    return arr[0].val;
}
)";
  c0::Driver drv;
  const c0::TacProgram tac = compile_to_tac(code, drv);
  // helper, main, hoisted lambda
  CHECK(tac.structs.size() == 1);
  CHECK(tac.functions.size() == 3);

  std::ostringstream tac_os;
  c0::emit_tac(tac, drv.symbols(), tac_os);
  const std::string tac_dump = tac_os.str();
  CHECK(tac_dump.find("lambda __c0_lambda_0") != std::string::npos);
  CHECK(tac_dump.find("call [lib] @printint, 1") != std::string::npos);
  CHECK(tac_dump.find("call_indirect") != std::string::npos);

  // arr[idx].val += 5 should emit exactly 3 IndexAddr instructions total (one
  // for +=, one for ++, one for return arr[0].val).
  std::size_t index_addr_count = 0;
  for (const auto &q : tac.functions[1].quads) {
    if (q.op == c0::TacOp::IndexAddr) {
      ++index_addr_count;
    }
  }
  CHECK(index_addr_count == 3);

  std::ostringstream ll_os;
  c0::emit_llvm_ir(tac, drv.symbols(), "test.c0", ll_os);
  const std::string ll = ll_os.str();
  CHECK(ll.find("%struct.node = type { i32 }") != std::string::npos);
  CHECK(ll.find("define i32 @c0_main()") != std::string::npos);
  CHECK(ll.find("define i32 @c0_fn_helper(i32 %arg.0)") != std::string::npos);
  CHECK(ll.find("define internal i32 @__c0_lambda_0(i32 %arg.0)") !=
        std::string::npos);
  CHECK(ll.find("declare void @c0_lib_printint(i32)") != std::string::npos);
}

void test_optimizer_const_fold_and_dce() {
  const std::string code = R"(
#use <conio>
int main() {
    int folded = 2 * 3 + 4;
    int value = folded + 0;
    value = value * 1;
    if (false) {
        value = 999;
        if (value > 0) {
            printint(999);
        }
    }
    printint(value);
    return value - 10;
}
)";
  c0::Driver drv;
  c0::TacProgram tac = compile_to_tac(code, drv);
  const c0::TacOptStats stats = c0::optimize_tac(tac);
  CHECK(stats.quads_after < stats.quads_before);
  CHECK(stats.folded_constants > 0);
  CHECK(stats.eliminated_dead_quads > 0);
  CHECK(stats.eliminated_dead_blocks > 0);

  std::ostringstream oss;
  c0::emit_tac(tac, drv.symbols(), oss);
  const std::string opt_dump = oss.str();
  CHECK(opt_dump.find("999") == std::string::npos);
  CHECK(opt_dump.find("param 10") != std::string::npos);
  CHECK(opt_dump.find("return 0") != std::string::npos);
}

void test_optimizer_preserves_traps_and_wrapping() {
  const std::string code = R"(
int main() {
    int z = 0;
    int big = 2147483647 + 1;
    int d = 10 / z;
    int s = 1 << 32;
    return big + d + s;
}
)";
  c0::Driver drv;
  c0::TacProgram tac = compile_to_tac(code, drv);
  (void)c0::optimize_tac(tac);

  bool saw_wrapped_int_min = false;
  bool saw_div = false;
  bool saw_shl = false;
  for (const auto &q : tac.functions[0].quads) {
    if ((q.arg1.kind == c0::OperandKind::IntConst &&
         q.arg1.int_val == (-2147483647 - 1)) ||
        (q.arg2.kind == c0::OperandKind::IntConst &&
         q.arg2.int_val == (-2147483647 - 1))) {
      saw_wrapped_int_min = true;
    }
    if (q.op == c0::TacOp::Div) {
      saw_div = true;
    }
    if (q.op == c0::TacOp::Shl) {
      saw_shl = true;
    }
  }
  CHECK(saw_wrapped_int_min);
  CHECK(saw_div);
  CHECK(saw_shl);
}

} // namespace

int main() {
  test_short_circuit_ternary_and_loops();
  test_compound_assign_single_eval_and_callbacks();
  test_optimizer_const_fold_and_dce();
  test_optimizer_preserves_traps_and_wrapping();
  std::cout << "All TAC & LLVM backend unit tests passed!\n";
  return 0;
}
