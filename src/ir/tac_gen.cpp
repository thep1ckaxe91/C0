#include "c0/ir/tac_gen.h"

#include <cassert>
#include <cstdint>
#include <vector>

namespace c0 {

namespace {

TacOp binary_op_to_tac(BinaryOp op) noexcept {
  switch (op) {
  case BinaryOp::ADD:
    return TacOp::Add;
  case BinaryOp::SUB:
    return TacOp::Sub;
  case BinaryOp::MUL:
    return TacOp::Mul;
  case BinaryOp::DIV:
    return TacOp::Div;
  case BinaryOp::MOD:
    return TacOp::Mod;
  case BinaryOp::SHL:
    return TacOp::Shl;
  case BinaryOp::SHR:
    return TacOp::Shr;
  case BinaryOp::LT:
    return TacOp::Lt;
  case BinaryOp::LE:
    return TacOp::Le;
  case BinaryOp::GT:
    return TacOp::Gt;
  case BinaryOp::GE:
    return TacOp::Ge;
  case BinaryOp::EQ:
    return TacOp::Eq;
  case BinaryOp::NE:
    return TacOp::Ne;
  case BinaryOp::BIT_AND:
    return TacOp::BitAnd;
  case BinaryOp::BIT_XOR:
    return TacOp::BitXor;
  case BinaryOp::BIT_OR:
    return TacOp::BitOr;
  case BinaryOp::LOG_AND:
  case BinaryOp::LOG_OR:
    break;
  }
  return TacOp::Nop;
}

TacOp assign_op_to_tac(AssignOp op) noexcept {
  switch (op) {
  case AssignOp::ADD_ASSIGN:
    return TacOp::Add;
  case AssignOp::SUB_ASSIGN:
    return TacOp::Sub;
  case AssignOp::MUL_ASSIGN:
    return TacOp::Mul;
  case AssignOp::DIV_ASSIGN:
    return TacOp::Div;
  case AssignOp::MOD_ASSIGN:
    return TacOp::Mod;
  case AssignOp::AND_ASSIGN:
    return TacOp::BitAnd;
  case AssignOp::XOR_ASSIGN:
    return TacOp::BitXor;
  case AssignOp::OR_ASSIGN:
    return TacOp::BitOr;
  case AssignOp::SHL_ASSIGN:
    return TacOp::Shl;
  case AssignOp::SHR_ASSIGN:
    return TacOp::Shr;
  case AssignOp::ASSIGN:
    break;
  }
  return TacOp::Nop;
}

struct LoopTargets {
  uint32_t continue_label{0};
  uint32_t break_label{0};
};

class TacBuilder {
public:
  TacBuilder(SymbolTable &symbols, TypeContext &types)
      : symbols_(symbols), types_(types) {}

  TacProgram build(const Program &program) {
    TacProgram tac_prog;

    for (const TopDecl *decl : program.decls) {
      if (!decl) {
        continue;
      }
      if (decl->ast_kind == ASTKind::StructDef) {
        const auto *sd = static_cast<const StructDef *>(decl);
        if (sd->struct_desc != nullptr) {
          tac_prog.structs.push_back(sd->struct_desc);
        }
      }
    }

    for (const TopDecl *decl : program.decls) {
      if (decl && decl->ast_kind == ASTKind::FnDef) {
        const auto *fn_def = static_cast<const FnDef *>(decl);
        tac_prog.functions.push_back(lower_fn_def(*fn_def));
      }
    }

    for (const LambdaExp *lambda : program.hoisted_lambdas) {
      if (lambda != nullptr) {
        tac_prog.functions.push_back(lower_lambda_def(*lambda));
      }
    }

    return tac_prog;
  }

private:
  SymbolTable &symbols_;
  TypeContext &types_;
  TacFunction *cur_fn_{nullptr};
  uint32_t scope_depth_{0};
  std::vector<LoopTargets> loop_stack_;

  static uint32_t node_line(const ASTNode &node) noexcept {
    return node.range.start.line > 0
               ? static_cast<uint32_t>(node.range.start.line)
               : 0;
  }

  Operand fresh_temp(const SemType *ty) noexcept {
    return Operand::temp(cur_fn_->next_temp_id++, ty);
  }

  uint32_t fresh_label() noexcept { return cur_fn_->next_label_id++; }

  void emit(TacOp op, Operand arg1, Operand arg2, Operand result,
            uint32_t line = 0, bool is_library_call = false) {
    cur_fn_->quads.push_back(
        Quad{op, is_library_call, line, arg1, arg2, result});
  }

  void emit_label(uint32_t label_id, uint32_t line = 0) {
    emit(TacOp::Label, Operand::none(), Operand::none(),
         Operand::label(label_id), line);
  }

  void emit_jump(uint32_t label_id, uint32_t line = 0) {
    emit(TacOp::Jump, Operand::none(), Operand::none(),
         Operand::label(label_id), line);
  }

  void init_function(TacFunction &fn, SymbolId name, bool is_lambda,
                     bool is_main, const SemType *signature,
                     uint32_t local_count,
                     const std::vector<ParamDecl *> &params) {
    fn.name = name;
    fn.is_lambda = is_lambda;
    fn.is_main = is_main;
    fn.signature = signature;
    fn.locals.resize(local_count);

    for (const ParamDecl *param : params) {
      if (!param || param->slot_id >= local_count) {
        continue;
      }
      fn.locals[param->slot_id] = TacLocalSlot{
          param->slot_id,
          param->symbol_id,
          param->sem_type,
          true,
          1,
          param->range.start};
    }
  }

  TacFunction lower_fn_def(const FnDef &fn_def) {
    TacFunction fn;
    const SymbolId name = fn_def.symbol_id != kInvalidSymbol
                              ? fn_def.symbol_id
                              : symbols_.intern(fn_def.name);
    init_function(fn, name, false, fn_def.name == "main", fn_def.fn_sig,
                  fn_def.local_count, fn_def.params);
    lower_body(fn, fn_def.body);
    return fn;
  }

  TacFunction lower_lambda_def(const LambdaExp &lambda) {
    TacFunction fn;
    init_function(fn, lambda.synthesized_name, true, false, lambda.fn_sig,
                  lambda.local_count, lambda.params);
    lower_body(fn, lambda.body);
    return fn;
  }

  void lower_body(TacFunction &fn, const BlockStmt *body) {
    cur_fn_ = &fn;
    scope_depth_ = 1;
    loop_stack_.clear();
    if (body != nullptr) {
      lower_block(*body, false);
    }
    cur_fn_ = nullptr;
  }

  void lower_block(const BlockStmt &block, bool create_scope = true) {
    if (create_scope) {
      ++scope_depth_;
    }
    for (const Stmt *stmt : block.stmts) {
      if (stmt != nullptr) {
        lower_stmt(*stmt);
      }
    }
    if (create_scope) {
      --scope_depth_;
    }
  }

  void lower_stmt(const Stmt &stmt) {
    const uint32_t line = node_line(stmt);
    switch (stmt.ast_kind) {
    case ASTKind::BlockStmt:
      lower_block(static_cast<const BlockStmt &>(stmt), true);
      return;

    case ASTKind::ExprStmt: {
      const auto &es = static_cast<const ExprStmt &>(stmt);
      if (es.expr != nullptr) {
        (void)lower_rvalue(*es.expr);
      }
      return;
    }

    case ASTKind::VarDeclStmt: {
      const auto &decl = static_cast<const VarDeclStmt &>(stmt);
      if (decl.slot_id < cur_fn_->locals.size()) {
        cur_fn_->locals[decl.slot_id] = TacLocalSlot{
            decl.slot_id,
            decl.symbol_id,
            decl.sem_type,
            false,
            scope_depth_,
            decl.range.start};
      }
      if (decl.init != nullptr) {
        const Operand val = lower_rvalue(*decl.init);
        const Operand dst =
            Operand::local(decl.slot_id, decl.symbol_id, decl.sem_type);
        emit(TacOp::Copy, val, Operand::none(), dst, line);
      }
      return;
    }

    case ASTKind::AssignStmt: {
      const auto &assign = static_cast<const AssignStmt &>(stmt);
      lower_assign(assign);
      return;
    }

    case ASTKind::IncDecStmt: {
      const auto &inc = static_cast<const IncDecStmt &>(stmt);
      lower_inc_dec(inc);
      return;
    }

    case ASTKind::IfStmt: {
      const auto &ifs = static_cast<const IfStmt &>(stmt);
      const Operand cond = lower_rvalue(*ifs.cond);
      const uint32_t else_lbl = fresh_label();
      if (ifs.else_branch == nullptr) {
        emit(TacOp::BranchIfFalse, cond, Operand::none(),
             Operand::label(else_lbl), line);
        lower_stmt(*ifs.then_branch);
        emit_label(else_lbl, line);
      } else {
        const uint32_t end_lbl = fresh_label();
        emit(TacOp::BranchIfFalse, cond, Operand::none(),
             Operand::label(else_lbl), line);
        lower_stmt(*ifs.then_branch);
        emit_jump(end_lbl, line);
        emit_label(else_lbl, line);
        lower_stmt(*ifs.else_branch);
        emit_label(end_lbl, line);
      }
      return;
    }

    case ASTKind::WhileStmt: {
      const auto &ws = static_cast<const WhileStmt &>(stmt);
      ++scope_depth_;
      const uint32_t cond_lbl = fresh_label();
      const uint32_t end_lbl = fresh_label();
      emit_label(cond_lbl, line);
      const Operand cond = lower_rvalue(*ws.cond);
      emit(TacOp::BranchIfFalse, cond, Operand::none(),
           Operand::label(end_lbl), line);
      loop_stack_.push_back(LoopTargets{cond_lbl, end_lbl});
      lower_stmt(*ws.body);
      loop_stack_.pop_back();
      emit_jump(cond_lbl, line);
      emit_label(end_lbl, line);
      --scope_depth_;
      return;
    }

    case ASTKind::ForStmt: {
      const auto &fs = static_cast<const ForStmt &>(stmt);
      ++scope_depth_;
      if (fs.init != nullptr) {
        lower_stmt(*fs.init);
      }
      const uint32_t cond_lbl = fresh_label();
      const uint32_t end_lbl = fresh_label();
      const uint32_t continue_lbl =
          (fs.step != nullptr) ? fresh_label() : cond_lbl;

      emit_label(cond_lbl, line);
      const Operand cond = lower_rvalue(*fs.cond);
      emit(TacOp::BranchIfFalse, cond, Operand::none(),
           Operand::label(end_lbl), line);

      loop_stack_.push_back(LoopTargets{continue_lbl, end_lbl});
      lower_stmt(*fs.body);
      loop_stack_.pop_back();

      if (fs.step != nullptr) {
        emit_label(continue_lbl, node_line(*fs.step));
        lower_stmt(*fs.step);
      }
      emit_jump(cond_lbl, line);
      emit_label(end_lbl, line);
      --scope_depth_;
      return;
    }

    case ASTKind::ReturnStmt: {
      const auto &ret = static_cast<const ReturnStmt &>(stmt);
      if (ret.val != nullptr) {
        const Operand val = lower_rvalue(*ret.val);
        emit(TacOp::Return, val, Operand::none(), Operand::none(), line);
      } else {
        emit(TacOp::Return, Operand::none(), Operand::none(), Operand::none(),
             line);
      }
      return;
    }

    case ASTKind::AssertStmt: {
      const auto &as = static_cast<const AssertStmt &>(stmt);
      const Operand cond = lower_rvalue(*as.cond);
      emit(TacOp::Assert, cond, Operand::int_const(line, types_.int_type()),
           Operand::none(), line);
      return;
    }

    case ASTKind::ErrorStmt: {
      const auto &es = static_cast<const ErrorStmt &>(stmt);
      const Operand msg = lower_rvalue(*es.msg);
      emit(TacOp::Error, msg, Operand::none(), Operand::none(), line);
      return;
    }

    case ASTKind::BreakStmt:
      assert(!loop_stack_.empty());
      emit_jump(loop_stack_.back().break_label, line);
      return;

    case ASTKind::ContinueStmt:
      assert(!loop_stack_.empty());
      emit_jump(loop_stack_.back().continue_label, line);
      return;

    default:
      return;
    }
  }

  void lower_assign(const AssignStmt &assign) {
    const uint32_t line = node_line(assign);
    if (assign.lhs->ast_kind == ASTKind::VarExp) {
      const auto &var = static_cast<const VarExp &>(*assign.lhs);
      const Operand dst = Operand::local(var.slot_id, var.symbol_id, var.sem_type);
      const Operand rhs = lower_rvalue(*assign.rhs);
      if (assign.op == AssignOp::ASSIGN) {
        emit(TacOp::Copy, rhs, Operand::none(), dst, line);
      } else {
        const Operand tmp = fresh_temp(var.sem_type);
        emit(assign_op_to_tac(assign.op), dst, rhs, tmp, line);
        emit(TacOp::Copy, tmp, Operand::none(), dst, line);
      }
      return;
    }

    // Compound assignment evaluates lvalue address once (left-to-right before rhs?
    // C0 evaluates lhs lvalue address first, then rhs, matching C0 ref!).
    const Operand addr = lower_addr(*assign.lhs);
    const Operand rhs = lower_rvalue(*assign.rhs);
    if (assign.op == AssignOp::ASSIGN) {
      emit(TacOp::Store, rhs, Operand::none(), addr, line);
    } else {
      const Operand old_val = fresh_temp(assign.lhs->sem_type);
      emit(TacOp::Load, addr, Operand::none(), old_val, line);
      const Operand new_val = fresh_temp(assign.lhs->sem_type);
      emit(assign_op_to_tac(assign.op), old_val, rhs, new_val, line);
      emit(TacOp::Store, new_val, Operand::none(), addr, line);
    }
  }

  void lower_inc_dec(const IncDecStmt &inc) {
    const uint32_t line = node_line(inc);
    const TacOp op = inc.is_inc ? TacOp::Add : TacOp::Sub;
    const Operand one = Operand::int_const(1, types_.int_type());

    if (inc.target->ast_kind == ASTKind::VarExp) {
      const auto &var = static_cast<const VarExp &>(*inc.target);
      const Operand dst = Operand::local(var.slot_id, var.symbol_id, var.sem_type);
      const Operand tmp = fresh_temp(var.sem_type);
      emit(op, dst, one, tmp, line);
      emit(TacOp::Copy, tmp, Operand::none(), dst, line);
      return;
    }

    const Operand addr = lower_addr(*inc.target);
    const Operand old_val = fresh_temp(inc.target->sem_type);
    emit(TacOp::Load, addr, Operand::none(), old_val, line);
    const Operand new_val = fresh_temp(inc.target->sem_type);
    emit(op, old_val, one, new_val, line);
    emit(TacOp::Store, new_val, Operand::none(), addr, line);
  }

  Operand lower_addr(const Exp &expr) {
    const uint32_t line = node_line(expr);
    switch (expr.ast_kind) {
    case ASTKind::UnaryExp: {
      const auto &un = static_cast<const UnaryExp &>(expr);
      assert(un.op == UnaryOp::DEREF);
      return lower_rvalue(*un.operand);
    }

    case ASTKind::FieldExp: {
      const auto &fld = static_cast<const FieldExp &>(expr);
      const Operand base_ptr =
          fld.is_arrow ? lower_rvalue(*fld.base) : lower_addr(*fld.base);
      const Operand fld_ptr = fresh_temp(types_.get_pointer(fld.sem_type));
      emit(TacOp::FieldAddr, base_ptr,
           Operand::int_const(static_cast<int32_t>(fld.field_index),
                              types_.int_type()),
           fld_ptr, line);
      return fld_ptr;
    }

    case ASTKind::IndexExp: {
      const auto &idx = static_cast<const IndexExp &>(expr);
      const Operand arr = lower_rvalue(*idx.base);
      const Operand index = lower_rvalue(*idx.index);
      const Operand elem_ptr = fresh_temp(types_.get_pointer(idx.sem_type));
      emit(TacOp::IndexAddr, arr, index, elem_ptr, line);
      return elem_ptr;
    }

    default:
      assert(false && "lower_addr called on non-memory lvalue expression");
      return Operand::none();
    }
  }

  Operand lower_rvalue(const Exp &expr) {
    const uint32_t line = node_line(expr);
    switch (expr.ast_kind) {
    case ASTKind::IntLitExp: {
      const auto &lit = static_cast<const IntLitExp &>(expr);
      return Operand::int_const(lit.val, expr.sem_type);
    }

    case ASTKind::BoolLitExp: {
      const auto &lit = static_cast<const BoolLitExp &>(expr);
      return Operand::bool_const(lit.val, expr.sem_type);
    }

    case ASTKind::CharLitExp: {
      const auto &lit = static_cast<const CharLitExp &>(expr);
      return Operand::char_const(lit.val, expr.sem_type);
    }

    case ASTKind::StringLitExp: {
      const auto &lit = static_cast<const StringLitExp &>(expr);
      const SymbolId str_id = symbols_.intern(lit.val);
      return Operand::string_const(str_id, expr.sem_type);
    }

    case ASTKind::NullLitExp:
      return Operand::null_const(expr.sem_type);

    case ASTKind::VarExp: {
      const auto &var = static_cast<const VarExp &>(expr);
      return Operand::local(var.slot_id, var.symbol_id, var.sem_type);
    }

    case ASTKind::BinaryExp: {
      const auto &bin = static_cast<const BinaryExp &>(expr);
      if (bin.op == BinaryOp::LOG_AND) {
        const Operand res = fresh_temp(bin.sem_type);
        const uint32_t false_lbl = fresh_label();
        const uint32_t end_lbl = fresh_label();
        const Operand lhs = lower_rvalue(*bin.lhs);
        emit(TacOp::BranchIfFalse, lhs, Operand::none(),
             Operand::label(false_lbl), line);
        const Operand rhs = lower_rvalue(*bin.rhs);
        emit(TacOp::Copy, rhs, Operand::none(), res, line);
        emit_jump(end_lbl, line);
        emit_label(false_lbl, line);
        emit(TacOp::Copy, Operand::bool_const(false, types_.bool_type()),
             Operand::none(), res, line);
        emit_label(end_lbl, line);
        return res;
      }
      if (bin.op == BinaryOp::LOG_OR) {
        const Operand res = fresh_temp(bin.sem_type);
        const uint32_t true_lbl = fresh_label();
        const uint32_t end_lbl = fresh_label();
        const Operand lhs = lower_rvalue(*bin.lhs);
        emit(TacOp::BranchIfTrue, lhs, Operand::none(),
             Operand::label(true_lbl), line);
        const Operand rhs = lower_rvalue(*bin.rhs);
        emit(TacOp::Copy, rhs, Operand::none(), res, line);
        emit_jump(end_lbl, line);
        emit_label(true_lbl, line);
        emit(TacOp::Copy, Operand::bool_const(true, types_.bool_type()),
             Operand::none(), res, line);
        emit_label(end_lbl, line);
        return res;
      }

      const Operand lhs = lower_rvalue(*bin.lhs);
      const Operand rhs = lower_rvalue(*bin.rhs);
      const Operand res = fresh_temp(bin.sem_type);
      emit(binary_op_to_tac(bin.op), lhs, rhs, res, line);
      return res;
    }

    case ASTKind::UnaryExp: {
      const auto &un = static_cast<const UnaryExp &>(expr);
      if (un.op == UnaryOp::ADDR_OF) {
        const auto &fn_var = static_cast<const VarExp &>(*un.operand);
        const Operand res = fresh_temp(un.sem_type);
        emit(TacOp::AddrOfFn,
             Operand::func_sym(fn_var.symbol_id, fn_var.sem_type),
             Operand::none(), res, line, fn_var.is_library_fn);
        return res;
      }
      if (un.op == UnaryOp::DEREF) {
        const Operand addr = lower_rvalue(*un.operand);
        const Operand res = fresh_temp(un.sem_type);
        emit(TacOp::Load, addr, Operand::none(), res, line);
        return res;
      }
      const Operand opnd = lower_rvalue(*un.operand);
      const Operand res = fresh_temp(un.sem_type);
      TacOp tac_op = TacOp::Neg;
      if (un.op == UnaryOp::BIT_NOT) {
        tac_op = TacOp::BitNot;
      } else if (un.op == UnaryOp::LOG_NOT) {
        tac_op = TacOp::LogNot;
      }
      emit(tac_op, opnd, Operand::none(), res, line);
      return res;
    }

    case ASTKind::TernaryExp: {
      const auto &tern = static_cast<const TernaryExp &>(expr);
      const Operand res = fresh_temp(tern.sem_type);
      const uint32_t false_lbl = fresh_label();
      const uint32_t end_lbl = fresh_label();

      const Operand cond = lower_rvalue(*tern.cond);
      emit(TacOp::BranchIfFalse, cond, Operand::none(),
           Operand::label(false_lbl), line);
      const Operand tv = lower_rvalue(*tern.true_branch);
      emit(TacOp::Copy, tv, Operand::none(), res, line);
      emit_jump(end_lbl, line);
      emit_label(false_lbl, line);
      const Operand fv = lower_rvalue(*tern.false_branch);
      emit(TacOp::Copy, fv, Operand::none(), res, line);
      emit_label(end_lbl, line);
      return res;
    }

    case ASTKind::CallExp:
      return lower_call(static_cast<const CallExp &>(expr));

    case ASTKind::FieldExp:
    case ASTKind::IndexExp: {
      const Operand addr = lower_addr(expr);
      const Operand res = fresh_temp(expr.sem_type);
      emit(TacOp::Load, addr, Operand::none(), res, line);
      return res;
    }

    case ASTKind::AllocExp: {
      const Operand res = fresh_temp(expr.sem_type);
      emit(TacOp::Alloc, Operand::none(), Operand::none(), res, line);
      return res;
    }

    case ASTKind::AllocArrayExp: {
      const auto &alloc = static_cast<const AllocArrayExp &>(expr);
      const Operand cnt = lower_rvalue(*alloc.count);
      const Operand res = fresh_temp(expr.sem_type);
      emit(TacOp::AllocArray, cnt, Operand::none(), res, line);
      return res;
    }

    case ASTKind::LambdaExp: {
      const auto &lam = static_cast<const LambdaExp &>(expr);
      const Operand res = fresh_temp(lam.sem_type);
      emit(TacOp::AddrOfFn,
           Operand::func_sym(lam.synthesized_name, lam.fn_sig), Operand::none(),
           res, line, false);
      return res;
    }

    default:
      return Operand::none();
    }
  }

  Operand lower_call(const CallExp &call) {
    const uint32_t line = node_line(call);
    Operand fn_ptr = Operand::none();

    // Evaluate indirect callee expression first (if indirect). If written as
    // (*fp)(...), extract fp directly without emitting a memory Load on a fn.
    if (call.call_kind == CallKind::IndirectFnPtr && call.callee != nullptr) {
      if (call.callee->ast_kind == ASTKind::UnaryExp) {
        const auto *un = static_cast<const UnaryExp *>(call.callee);
        if (un->op == UnaryOp::DEREF && un->operand != nullptr) {
          fn_ptr = lower_rvalue(*un->operand);
        } else {
          fn_ptr = lower_rvalue(*call.callee);
        }
      } else {
        fn_ptr = lower_rvalue(*call.callee);
      }
    }

    // Evaluate all arguments left-to-right before emitting contiguous Params so
    // nested calls like f(g(1, 2), h(3)) never interleave Param streams.
    Operand inline_args[8];
    std::vector<Operand> heap_args;
    Operand *arg_vals = inline_args;
    const std::size_t argc = call.args.size();
    if (argc > 8) {
      heap_args.resize(argc);
      arg_vals = heap_args.data();
    }
    for (std::size_t i = 0; i < argc; ++i) {
      arg_vals[i] = lower_rvalue(*call.args[i]);
    }
    for (std::size_t i = 0; i < argc; ++i) {
      emit(TacOp::Param, arg_vals[i], Operand::none(), Operand::none(), line);
    }

    const Operand res = (call.sem_type && !call.sem_type->is_void())
                            ? fresh_temp(call.sem_type)
                            : Operand::none();
    const Operand argc_op =
        Operand::int_const(static_cast<int32_t>(argc), types_.int_type());

    if (call.call_kind == CallKind::DirectFn) {
      const SemType *sig =
          (call.callee && call.callee->sem_type) ? call.callee->sem_type : nullptr;
      emit(TacOp::Call, Operand::func_sym(call.callee_symbol, sig), argc_op, res,
           line, call.is_library_fn);
    } else if (call.call_kind == CallKind::InlineLambda) {
      const SemType *sig =
          call.resolved_lambda ? call.resolved_lambda->fn_sig : nullptr;
      emit(TacOp::Call, Operand::func_sym(call.callee_symbol, sig), argc_op, res,
           line, false);
    } else {
      emit(TacOp::CallIndirect, fn_ptr, argc_op, res, line, false);
    }

    return res;
  }
};

} // namespace

TacProgram generate_tac(const Program &program, SymbolTable &symbols,
                        TypeContext &types) {
  TacBuilder builder(symbols, types);
  return builder.build(program);
}

} // namespace c0
