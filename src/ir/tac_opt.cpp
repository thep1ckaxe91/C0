#include "c0/ir/tac_opt.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace c0 {

namespace {

bool is_var(const Operand &op) noexcept {
  return op.kind == OperandKind::Temp || op.kind == OperandKind::Local;
}

bool same_operand(const Operand &a, const Operand &b) noexcept {
  if (a.kind != b.kind) {
    return false;
  }
  switch (a.kind) {
  case OperandKind::None:
    return true;
  case OperandKind::Temp:
  case OperandKind::Local:
  case OperandKind::Label:
    return a.id == b.id;
  case OperandKind::IntConst:
    return a.int_val == b.int_val;
  case OperandKind::BoolConst:
    return a.bool_val == b.bool_val;
  case OperandKind::CharConst:
    return a.char_val == b.char_val;
  case OperandKind::StringConst:
  case OperandKind::FuncSymbol:
    return a.sym_id == b.sym_id;
  case OperandKind::NullConst:
    return true;
  }
  return false;
}

int32_t wrap_add(int32_t a, int32_t b) noexcept {
  return static_cast<int32_t>(static_cast<uint32_t>(a) +
                              static_cast<uint32_t>(b));
}

int32_t wrap_sub(int32_t a, int32_t b) noexcept {
  return static_cast<int32_t>(static_cast<uint32_t>(a) -
                              static_cast<uint32_t>(b));
}

int32_t wrap_mul(int32_t a, int32_t b) noexcept {
  return static_cast<int32_t>(static_cast<uint32_t>(a) *
                              static_cast<uint32_t>(b));
}

int32_t wrap_neg(int32_t a) noexcept {
  return static_cast<int32_t>(0u - static_cast<uint32_t>(a));
}

int32_t arith_shr(int32_t a, int32_t k) noexcept {
  const uint32_t ua = static_cast<uint32_t>(a);
  const uint32_t uk = static_cast<uint32_t>(k);
  const uint32_t shifted = (a < 0) ? ~((~ua) >> uk) : (ua >> uk);
  return static_cast<int32_t>(shifted);
}

bool reads_arg1(const Quad &q) noexcept {
  switch (q.op) {
  case TacOp::Nop:
  case TacOp::Alloc:
  case TacOp::Label:
  case TacOp::Jump:
  case TacOp::AddrOfFn:
  case TacOp::Call:
    return false;
  default:
    return !q.arg1.is_none();
  }
}

bool reads_arg2(const Quad &q) noexcept {
  switch (q.op) {
  case TacOp::Add:
  case TacOp::Sub:
  case TacOp::Mul:
  case TacOp::Div:
  case TacOp::Mod:
  case TacOp::Shl:
  case TacOp::Shr:
  case TacOp::BitAnd:
  case TacOp::BitXor:
  case TacOp::BitOr:
  case TacOp::Eq:
  case TacOp::Ne:
  case TacOp::Lt:
  case TacOp::Le:
  case TacOp::Gt:
  case TacOp::Ge:
  case TacOp::IndexAddr:
    return !q.arg2.is_none();
  default:
    return false;
  }
}

bool reads_result_ptr(const Quad &q) noexcept {
  return q.op == TacOp::Store && !q.result.is_none();
}

bool writes_result_var(const Quad &q) noexcept {
  if (q.op == TacOp::Store || q.op == TacOp::Label || q.op == TacOp::Jump ||
      q.op == TacOp::BranchIfTrue || q.op == TacOp::BranchIfFalse ||
      q.op == TacOp::Nop) {
    return false;
  }
  return is_var(q.result);
}

bool is_pure_def_op(TacOp op) noexcept {
  switch (op) {
  case TacOp::Copy:
  case TacOp::Add:
  case TacOp::Sub:
  case TacOp::Mul:
  case TacOp::BitAnd:
  case TacOp::BitXor:
  case TacOp::BitOr:
  case TacOp::Eq:
  case TacOp::Ne:
  case TacOp::Lt:
  case TacOp::Le:
  case TacOp::Gt:
  case TacOp::Ge:
  case TacOp::Neg:
  case TacOp::BitNot:
  case TacOp::LogNot:
  case TacOp::AddrOfFn:
    return true;
  default:
    return false;
  }
}

bool fold_and_simplify_quad(Quad &q, TacOptStats &stats) {
  // 1. Unary constant folding
  if (q.op == TacOp::Neg && q.arg1.kind == OperandKind::IntConst) {
    q.op = TacOp::Copy;
    q.arg1 = Operand::int_const(wrap_neg(q.arg1.int_val), q.result.type);
    q.arg2 = Operand::none();
    ++stats.folded_constants;
    return true;
  }
  if (q.op == TacOp::BitNot && q.arg1.kind == OperandKind::IntConst) {
    q.op = TacOp::Copy;
    q.arg1 = Operand::int_const(~q.arg1.int_val, q.result.type);
    q.arg2 = Operand::none();
    ++stats.folded_constants;
    return true;
  }
  if (q.op == TacOp::LogNot && q.arg1.kind == OperandKind::BoolConst) {
    q.op = TacOp::Copy;
    q.arg1 = Operand::bool_const(!q.arg1.bool_val, q.result.type);
    q.arg2 = Operand::none();
    ++stats.folded_constants;
    return true;
  }

  // 2. Binary constant folding on int literals (preserving C0 traps)
  if (q.arg1.kind == OperandKind::IntConst &&
      q.arg2.kind == OperandKind::IntConst) {
    const int32_t a = q.arg1.int_val;
    const int32_t b = q.arg2.int_val;
    bool folded_int = false;
    int32_t iv = 0;
    bool folded_bool = false;
    bool bv = false;

    switch (q.op) {
    case TacOp::Add:
      iv = wrap_add(a, b);
      folded_int = true;
      break;
    case TacOp::Sub:
      iv = wrap_sub(a, b);
      folded_int = true;
      break;
    case TacOp::Mul:
      iv = wrap_mul(a, b);
      folded_int = true;
      break;
    case TacOp::Div:
      if (b != 0 &&
          !(a == std::numeric_limits<int32_t>::min() && b == -1)) {
        iv = a / b;
        folded_int = true;
      }
      break;
    case TacOp::Mod:
      if (b != 0 &&
          !(a == std::numeric_limits<int32_t>::min() && b == -1)) {
        iv = a % b;
        folded_int = true;
      }
      break;
    case TacOp::Shl:
      if (b >= 0 && b < 32) {
        iv = static_cast<int32_t>(static_cast<uint32_t>(a)
                                  << static_cast<uint32_t>(b));
        folded_int = true;
      }
      break;
    case TacOp::Shr:
      if (b >= 0 && b < 32) {
        iv = arith_shr(a, b);
        folded_int = true;
      }
      break;
    case TacOp::BitAnd:
      iv = a & b;
      folded_int = true;
      break;
    case TacOp::BitXor:
      iv = a ^ b;
      folded_int = true;
      break;
    case TacOp::BitOr:
      iv = a | b;
      folded_int = true;
      break;
    case TacOp::Eq:
      bv = (a == b);
      folded_bool = true;
      break;
    case TacOp::Ne:
      bv = (a != b);
      folded_bool = true;
      break;
    case TacOp::Lt:
      bv = (a < b);
      folded_bool = true;
      break;
    case TacOp::Le:
      bv = (a <= b);
      folded_bool = true;
      break;
    case TacOp::Gt:
      bv = (a > b);
      folded_bool = true;
      break;
    case TacOp::Ge:
      bv = (a >= b);
      folded_bool = true;
      break;
    default:
      break;
    }

    if (folded_int) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(iv, q.result.type);
      q.arg2 = Operand::none();
      ++stats.folded_constants;
      return true;
    }
    if (folded_bool) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::bool_const(bv, q.result.type);
      q.arg2 = Operand::none();
      ++stats.folded_constants;
      return true;
    }
  }

  // 3. Char, bool, and null literal comparisons
  if (q.arg1.kind == OperandKind::CharConst &&
      q.arg2.kind == OperandKind::CharConst) {
    const unsigned char a = static_cast<unsigned char>(q.arg1.char_val);
    const unsigned char b = static_cast<unsigned char>(q.arg2.char_val);
    bool bv = false;
    bool folded = true;
    switch (q.op) {
    case TacOp::Eq:
      bv = (a == b);
      break;
    case TacOp::Ne:
      bv = (a != b);
      break;
    case TacOp::Lt:
      bv = (a < b);
      break;
    case TacOp::Le:
      bv = (a <= b);
      break;
    case TacOp::Gt:
      bv = (a > b);
      break;
    case TacOp::Ge:
      bv = (a >= b);
      break;
    default:
      folded = false;
      break;
    }
    if (folded) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::bool_const(bv, q.result.type);
      q.arg2 = Operand::none();
      ++stats.folded_constants;
      return true;
    }
  }

  if (q.arg1.kind == OperandKind::BoolConst &&
      q.arg2.kind == OperandKind::BoolConst &&
      (q.op == TacOp::Eq || q.op == TacOp::Ne)) {
    const bool bv = (q.op == TacOp::Eq) ? (q.arg1.bool_val == q.arg2.bool_val)
                                        : (q.arg1.bool_val != q.arg2.bool_val);
    q.op = TacOp::Copy;
    q.arg1 = Operand::bool_const(bv, q.result.type);
    q.arg2 = Operand::none();
    ++stats.folded_constants;
    return true;
  }

  if (q.arg1.kind == OperandKind::NullConst &&
      q.arg2.kind == OperandKind::NullConst &&
      (q.op == TacOp::Eq || q.op == TacOp::Ne)) {
    q.arg1 = Operand::bool_const(q.op == TacOp::Eq, q.result.type);
    q.arg2 = Operand::none();
    q.op = TacOp::Copy; 
    ++stats.folded_constants;
    return true;
  }

  // 4. Algebraic identities
  const bool lhs_int = q.arg1.kind == OperandKind::IntConst;
  const bool rhs_int = q.arg2.kind == OperandKind::IntConst;
  const int32_t lv = lhs_int ? q.arg1.int_val : 0;
  const int32_t rv = rhs_int ? q.arg2.int_val : 0;

  switch (q.op) {
  case TacOp::Add:
    if (rhs_int && rv == 0) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (lhs_int && lv == 0) {
      q.op = TacOp::Copy;
      q.arg1 = q.arg2;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Sub:
    if (rhs_int && rv == 0) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (same_operand(q.arg1, q.arg2)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(0, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Mul:
    if ((rhs_int && rv == 0) || (lhs_int && lv == 0)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(0, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (rhs_int && rv == 1) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (lhs_int && lv == 1) {
      q.op = TacOp::Copy;
      q.arg1 = q.arg2;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Div:
    if (rhs_int && rv == 1) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Mod:
    if (rhs_int && rv == 1) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(0, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Shl:
  case TacOp::Shr:
    if (rhs_int && rv == 0) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::BitAnd:
    if ((rhs_int && rv == 0) || (lhs_int && lv == 0)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(0, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (rhs_int && rv == -1) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (lhs_int && lv == -1) {
      q.op = TacOp::Copy;
      q.arg1 = q.arg2;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (same_operand(q.arg1, q.arg2)) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::BitOr:
    if (rhs_int && rv == 0) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (lhs_int && lv == 0) {
      q.op = TacOp::Copy;
      q.arg1 = q.arg2;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if ((rhs_int && rv == -1) || (lhs_int && lv == -1)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(-1, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (same_operand(q.arg1, q.arg2)) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::BitXor:
    if (rhs_int && rv == 0) {
      q.op = TacOp::Copy;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (lhs_int && lv == 0) {
      q.op = TacOp::Copy;
      q.arg1 = q.arg2;
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    if (same_operand(q.arg1, q.arg2)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::int_const(0, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Eq:
  case TacOp::Le:
  case TacOp::Ge:
    if (is_var(q.arg1) && same_operand(q.arg1, q.arg2)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::bool_const(true, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  case TacOp::Ne:
  case TacOp::Lt:
  case TacOp::Gt:
    if (is_var(q.arg1) && same_operand(q.arg1, q.arg2)) {
      q.op = TacOp::Copy;
      q.arg1 = Operand::bool_const(false, q.result.type);
      q.arg2 = Operand::none();
      ++stats.algebraic_simplifications;
      return true;
    }
    break;

  default:
    break;
  }

  return false;
}

bool propagate_copies_in_blocks(TacFunction &fn, TacOptStats &stats) {
  bool changed = false;
  std::vector<Operand> temp_vals(fn.next_temp_id, Operand::none());
  std::vector<Operand> local_vals(fn.locals.size(), Operand::none());

  auto reset_state = [&]() {
    std::fill(temp_vals.begin(), temp_vals.end(), Operand::none());
    std::fill(local_vals.begin(), local_vals.end(), Operand::none());
  };

  auto get_known = [&](const Operand &op) -> Operand {
    if (op.kind == OperandKind::Temp && op.id < temp_vals.size()) {
      return temp_vals[op.id];
    }
    if (op.kind == OperandKind::Local && op.id < local_vals.size()) {
      return local_vals[op.id];
    }
    return Operand::none();
  };

  auto resolve = [&](Operand op) -> Operand {
    for (int hop = 0; hop < 8; ++hop) {
      const Operand next = get_known(op);
      if (next.is_none()) {
        break;
      }
      // Preserve debug_name only if substituting a Local; constants win directly.
      op = next;
    }
    return op;
  };

  auto kill_var = [&](const Operand &dst) {
    if (dst.kind == OperandKind::Temp && dst.id < temp_vals.size()) {
      temp_vals[dst.id] = Operand::none();
    } else if (dst.kind == OperandKind::Local && dst.id < local_vals.size()) {
      local_vals[dst.id] = Operand::none();
    }
    for (Operand &entry : temp_vals) {
      if (same_operand(entry, dst)) {
        entry = Operand::none();
      }
    }
    for (Operand &entry : local_vals) {
      if (same_operand(entry, dst)) {
        entry = Operand::none();
      }
    }
  };

  for (Quad &q : fn.quads) {
    if (q.op == TacOp::Label) {
      reset_state();
      continue;
    }
    if (q.op == TacOp::Nop) {
      continue;
    }

    // 1. Substitute read operands BEFORE invalidating dst.
    if (reads_arg1(q) && is_var(q.arg1)) {
      const Operand repl = resolve(q.arg1);
      if (!same_operand(repl, q.arg1)) {
        // Keep type from original operand when substituting NullConst etc.
        q.arg1 = repl;
        if (q.arg1.type == nullptr) {
          q.arg1.type = q.result.type;
        }
        ++stats.propagated_values;
        changed = true;
      }
    }
    if (reads_arg2(q) && is_var(q.arg2)) {
      const Operand repl = resolve(q.arg2);
      if (!same_operand(repl, q.arg2)) {
        q.arg2 = repl;
        ++stats.propagated_values;
        changed = true;
      }
    }
    if (reads_result_ptr(q) && is_var(q.result)) {
      const Operand repl = resolve(q.result);
      if (!same_operand(repl, q.result)) {
        q.result = repl;
        ++stats.propagated_values;
        changed = true;
      }
    }

    // 2. Kill stale mappings referencing overwritten result, then record Copy.
    if (writes_result_var(q)) {
      kill_var(q.result);
      if (q.op == TacOp::Copy &&
          (is_var(q.arg1) || q.arg1.is_const()) &&
          !same_operand(q.arg1, q.result)) {
        if (q.result.kind == OperandKind::Temp &&
            q.result.id < temp_vals.size()) {
          temp_vals[q.result.id] = q.arg1;
        } else if (q.result.kind == OperandKind::Local &&
                   q.result.id < local_vals.size()) {
          local_vals[q.result.id] = q.arg1;
        }
      }
    }

    if (q.op == TacOp::Jump || q.op == TacOp::Return ||
        q.op == TacOp::Error) {
      reset_state();
    }
  }

  return changed;
}

bool simplify_cfg_and_branches(TacFunction &fn, TacOptStats &stats) {
  bool changed = false;

  // 1. Fold constant conditional branches
  for (Quad &q : fn.quads) {
    if (q.op == TacOp::BranchIfTrue && q.arg1.kind == OperandKind::BoolConst) {
      if (q.arg1.bool_val) {
        q.op = TacOp::Jump;
        q.arg1 = Operand::none();
      } else {
        q.op = TacOp::Nop;
        q.arg1 = Operand::none();
        q.result = Operand::none();
      }
      ++stats.simplified_branches;
      changed = true;
    } else if (q.op == TacOp::BranchIfFalse &&
               q.arg1.kind == OperandKind::BoolConst) {
      if (!q.arg1.bool_val) {
        q.op = TacOp::Jump;
        q.arg1 = Operand::none();
      } else {
        q.op = TacOp::Nop;
        q.arg1 = Operand::none();
        q.result = Operand::none();
      }
      ++stats.simplified_branches;
      changed = true;
    }
  }

  // Strip Nops before building CFG blocks
  fn.quads.erase(std::remove_if(fn.quads.begin(), fn.quads.end(),
                                [](const Quad &q) {
                                  return q.op == TacOp::Nop;
                                }),
                 fn.quads.end());

  if (fn.quads.empty()) {
    return changed;
  }

  // 2. Partition into basic blocks (drop intra-block post-terminator dead quads)
  struct Block {
    std::size_t begin{0};
    std::size_t end{0};
    bool ends_in_jump{false};
    bool ends_in_branch{false};
    bool ends_in_noreturn{false};
    uint32_t branch_target{0};
  };

  std::vector<Block> blocks;
  std::vector<uint32_t> label_to_block(fn.next_label_id,
                                       std::numeric_limits<uint32_t>::max());

  std::size_t idx = 0;
  while (idx < fn.quads.size()) {
    Block blk;
    blk.begin = idx;
    if (fn.quads[idx].op == TacOp::Label) {
      const uint32_t lid = fn.quads[idx].result.id;
      if (lid < label_to_block.size()) {
        label_to_block[lid] = static_cast<uint32_t>(blocks.size());
      }
      ++idx;
    }
    while (idx < fn.quads.size() && fn.quads[idx].op != TacOp::Label) {
      const Quad &q = fn.quads[idx];
      ++idx;
      if (q.op == TacOp::Jump) {
        blk.ends_in_jump = true;
        blk.branch_target = q.result.id;
        break;
      }
      if (q.op == TacOp::BranchIfTrue || q.op == TacOp::BranchIfFalse) {
        blk.ends_in_branch = true;
        blk.branch_target = q.result.id;
        break;
      }
      if (q.op == TacOp::Return || q.op == TacOp::Error) {
        blk.ends_in_noreturn = true;
        break;
      }
    }
    blk.end = idx;
    // Skip unreachable quads immediately following Jump/Return/Error (NOT conditional branches!)
    if (blk.ends_in_jump || blk.ends_in_noreturn) {
      while (idx < fn.quads.size() && fn.quads[idx].op != TacOp::Label) {
        ++stats.eliminated_dead_quads;
        ++idx;
        changed = true;
      }
    }
    blocks.push_back(blk);
  }

  // 3. BFS from entry block 0
  std::vector<uint8_t> reachable(blocks.size(), 0);
  std::vector<uint32_t> worklist;
  if (!blocks.empty()) {
    reachable[0] = 1;
    worklist.push_back(0);
  }
  for (std::size_t wi = 0; wi < worklist.size(); ++wi) {
    const uint32_t bi = worklist[wi];
    const Block &blk = blocks[bi];
    auto push_succ = [&](uint32_t target_blk) {
      if (target_blk < blocks.size() && !reachable[target_blk]) {
        reachable[target_blk] = 1;
        worklist.push_back(target_blk);
      }
    };
    if (blk.ends_in_jump) {
      if (blk.branch_target < label_to_block.size()) {
        push_succ(label_to_block[blk.branch_target]);
      }
    } else if (blk.ends_in_branch) {
      if (blk.branch_target < label_to_block.size()) {
        push_succ(label_to_block[blk.branch_target]);
      }
      push_succ(bi + 1);
    } else if (!blk.ends_in_noreturn) {
      push_succ(bi + 1);
    }
  }

  std::vector<Quad> rebuilt;
  rebuilt.reserve(fn.quads.size());
  for (std::size_t bi = 0; bi < blocks.size(); ++bi) {
    if (!reachable[bi]) {
      stats.eliminated_dead_blocks += 1;
      stats.eliminated_dead_quads +=
          static_cast<uint32_t>(blocks[bi].end - blocks[bi].begin);
      changed = true;
      continue;
    }
    for (std::size_t k = blocks[bi].begin; k < blocks[bi].end; ++k) {
      rebuilt.push_back(fn.quads[k]);
    }
  }
  fn.quads.swap(rebuilt);

  // 4. Remove redundant fallthrough jumps (Jump L immediately before Label L)
  //    and unreferenced Labels so sequential blocks fuse.
  for (std::size_t i = 0; i + 1 < fn.quads.size(); ++i) {
    if (fn.quads[i].op == TacOp::Jump &&
        fn.quads[i + 1].op == TacOp::Label &&
        fn.quads[i].result.id == fn.quads[i + 1].result.id) {
      fn.quads[i].op = TacOp::Nop;
      ++stats.simplified_branches;
      changed = true;
    }
  }

  std::vector<uint32_t> label_refs(fn.next_label_id, 0);
  for (const Quad &q : fn.quads) {
    if (q.op == TacOp::Jump || q.op == TacOp::BranchIfTrue ||
        q.op == TacOp::BranchIfFalse) {
      if (q.result.id < label_refs.size()) {
        ++label_refs[q.result.id];
      }
    }
  }
  for (Quad &q : fn.quads) {
    if (q.op == TacOp::Label && q.result.id < label_refs.size() &&
        label_refs[q.result.id] == 0) {
      q.op = TacOp::Nop;
      ++stats.eliminated_dead_quads;
      changed = true;
    }
  }

  fn.quads.erase(std::remove_if(fn.quads.begin(), fn.quads.end(),
                                [](const Quad &q) {
                                  return q.op == TacOp::Nop;
                                }),
                 fn.quads.end());

  return changed;
}

bool eliminate_dead_code(TacFunction &fn, TacOptStats &stats) {
  bool changed = false;

  // 0. Remove trivial self-copies (x = x)
  for (Quad &q : fn.quads) {
    if (q.op == TacOp::Copy && is_var(q.result) &&
        same_operand(q.arg1, q.result)) {
      q.op = TacOp::Nop;
      ++stats.eliminated_dead_quads;
      changed = true;
    }
  }

  // 1. Global use-count pass: remove any pure def whose result is never read.
  std::vector<uint32_t> temp_uses(fn.next_temp_id, 0);
  std::vector<uint32_t> local_uses(fn.locals.size(), 0);

  auto add_use = [&](const Operand &op) {
    if (op.kind == OperandKind::Temp && op.id < temp_uses.size()) {
      ++temp_uses[op.id];
    } else if (op.kind == OperandKind::Local && op.id < local_uses.size()) {
      ++local_uses[op.id];
    }
  };

  for (const Quad &q : fn.quads) {
    if (q.op == TacOp::Nop) {
      continue;
    }
    if (reads_arg1(q)) {
      add_use(q.arg1);
    }
    if (reads_arg2(q)) {
      add_use(q.arg2);
    }
    if (reads_result_ptr(q)) {
      add_use(q.result);
    }
  }

  for (Quad &q : fn.quads) {
    if (is_pure_def_op(q.op) && is_var(q.result)) {
      const uint32_t uses =
          (q.result.kind == OperandKind::Temp && q.result.id < temp_uses.size())
              ? temp_uses[q.result.id]
          : (q.result.kind == OperandKind::Local &&
             q.result.id < local_uses.size())
              ? local_uses[q.result.id]
              : 1;
      if (uses == 0) {
        q.op = TacOp::Nop;
        ++stats.eliminated_dead_quads;
        changed = true;
      }
    }
  }

  // 2. Intra-block backward liveness DCE (eliminates overwritten dead stores
  //    to locals or temps within the same basic block).
  std::vector<uint8_t> live_temp(fn.next_temp_id, 1);
  std::vector<uint8_t> live_local(fn.locals.size(), 1);

  auto reset_live = [&]() {
    std::fill(live_temp.begin(), live_temp.end(), 1);
    std::fill(live_local.begin(), live_local.end(), 1);
  };
  auto is_live = [&](const Operand &op) -> bool {
    if (op.kind == OperandKind::Temp && op.id < live_temp.size()) {
      return live_temp[op.id] != 0;
    }
    if (op.kind == OperandKind::Local && op.id < live_local.size()) {
      return live_local[op.id] != 0;
    }
    return true;
  };
  auto set_live = [&](const Operand &op, uint8_t val) {
    if (op.kind == OperandKind::Temp && op.id < live_temp.size()) {
      live_temp[op.id] = val;
    } else if (op.kind == OperandKind::Local && op.id < live_local.size()) {
      live_local[op.id] = val;
    }
  };

  for (std::size_t ri = fn.quads.size(); ri > 0; --ri) {
    Quad &q = fn.quads[ri - 1];
    if (q.op == TacOp::Nop) {
      continue;
    }
    if (q.op == TacOp::Label || q.op == TacOp::Jump ||
        q.op == TacOp::BranchIfTrue || q.op == TacOp::BranchIfFalse) {
      reset_live();
      if (reads_arg1(q)) {
        set_live(q.arg1, 1);
      }
      continue;
    }
    if (q.op == TacOp::Return || q.op == TacOp::Error) {
      std::fill(live_temp.begin(), live_temp.end(), 0);
      std::fill(live_local.begin(), live_local.end(), 0);
      if (reads_arg1(q)) {
        set_live(q.arg1, 1);
      }
      continue;
    }

    if (writes_result_var(q)) {
      if (is_pure_def_op(q.op) && !is_live(q.result)) {
        q.op = TacOp::Nop;
        ++stats.eliminated_dead_quads;
        changed = true;
        continue;
      }
      set_live(q.result, 0);
    }

    if (reads_arg1(q)) {
      set_live(q.arg1, 1);
    }
    if (reads_arg2(q)) {
      set_live(q.arg2, 1);
    }
    if (reads_result_ptr(q)) {
      set_live(q.result, 1);
    }
  }

  fn.quads.erase(std::remove_if(fn.quads.begin(), fn.quads.end(),
                                [](const Quad &q) {
                                  return q.op == TacOp::Nop;
                                }),
                 fn.quads.end());

  return changed;
}

void optimize_function(TacFunction &fn, TacOptStats &stats) {
  constexpr uint32_t kMaxIterations = 8;
  for (uint32_t iter = 0; iter < kMaxIterations; ++iter) {
    bool iter_changed = false;

    for (Quad &q : fn.quads) {
      if (fold_and_simplify_quad(q, stats)) {
        iter_changed = true;
      }
    }
    if (propagate_copies_in_blocks(fn, stats)) {
      iter_changed = true;
      // Fold again immediately after propagation exposes constants.
      for (Quad &q : fn.quads) {
        if (fold_and_simplify_quad(q, stats)) {
          iter_changed = true;
        }
      }
    }
    if (simplify_cfg_and_branches(fn, stats)) {
      iter_changed = true;
    }
    if (eliminate_dead_code(fn, stats)) {
      iter_changed = true;
    }

    ++stats.iterations;
    if (!iter_changed) {
      break;
    }
  }
}

} // namespace

TacOptStats optimize_tac(TacProgram &program) {
  TacOptStats stats;
  for (const TacFunction &fn : program.functions) {
    stats.quads_before += static_cast<uint32_t>(fn.quads.size());
  }

  for (TacFunction &fn : program.functions) {
    optimize_function(fn, stats);
  }

  for (const TacFunction &fn : program.functions) {
    stats.quads_after += static_cast<uint32_t>(fn.quads.size());
  }
  return stats;
}

} // namespace c0
