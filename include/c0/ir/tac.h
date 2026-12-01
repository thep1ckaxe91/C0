#pragma once

#include "c0/ast.h"
#include "c0/memory/symbol_table.h"
#include "c0/typecheck/type_context.h"

#include <cstdint>
#include <type_traits>
#include <vector>

namespace c0 {

/// Dragon-Book (Section 6.2) Three-Address Code opcodes represented as
/// typed Quadruples: (op, arg1, arg2, result).
enum class TacOp : uint8_t {
  Nop = 0,

  // Data movement: result = arg1
  Copy,

  // Binary arithmetic / bitwise / shift: result = arg1 op arg2
  Add,
  Sub,
  Mul,
  Div,
  Mod,
  Shl,
  Shr,
  BitAnd,
  BitXor,
  BitOr,

  // Binary comparisons (result has SemType bool): result = arg1 relop arg2
  Eq,
  Ne,
  Lt,
  Le,
  Gt,
  Ge,

  // Unary operations: result = op arg1
  Neg,
  BitNot,
  LogNot,
  AddrOfFn, // arg1 is FuncSymbol; result is fn_sig*

  // Heap allocation & memory access
  Alloc,      // result = c0_alloc(sizeof(*result.type))
  AllocArray, // arg1 = count (int32); result = c0_alloc_array(elem, arg1)
  Load,       // result = *arg1
  Store,      // *result = arg1  (result holds destination pointer, arg1 holds value)
  FieldAddr,  // arg1 = struct ptr, arg2 = IntConst(field_index); result = field_ty*
  IndexAddr,  // arg1 = array ref (T[]), arg2 = index (int32); result = T*

  // Control flow
  Label,         // label definition: result = Label
  Jump,          // unconditional goto: result = Label
  BranchIfTrue,  // if arg1 goto result (Label)
  BranchIfFalse, // ifFalse arg1 goto result (Label)

  // Calls, return, runtime contracts
  Param,        // arg1 = argument value
  Call,         // arg1 = FuncSymbol, arg2 = IntConst(argc), result = Temp or None
  CallIndirect, // arg1 = fn ptr value, arg2 = IntConst(argc), result = Temp or None
  Return,       // arg1 = value or None (for void)
  Assert,       // arg1 = bool cond, arg2 = IntConst(line)
  Error         // arg1 = string msg
};

enum class OperandKind : uint8_t {
  None = 0,
  Temp,
  Local,
  IntConst,
  BoolConst,
  CharConst,
  StringConst,
  NullConst,
  FuncSymbol,
  Label
};

/// Single operand inside a TAC Quadruple. Trivially copyable for compact IR.
struct Operand {
  OperandKind kind{OperandKind::None};
  const SemType *type{nullptr};
  SymbolId debug_name{kInvalidSymbol};

  union {
    uint32_t id{0};   // Temp ID, Local slot_id, or Label ID
    int32_t int_val;  // IntConst
    bool bool_val;    // BoolConst
    char char_val;    // CharConst
    SymbolId sym_id;  // StringConst text or FuncSymbol name
  };

  bool is_none() const noexcept { return kind == OperandKind::None; }
  bool is_const() const noexcept {
    return kind == OperandKind::IntConst || kind == OperandKind::BoolConst ||
           kind == OperandKind::CharConst || kind == OperandKind::StringConst ||
           kind == OperandKind::NullConst;
  }

  static Operand none() noexcept { return Operand{}; }

  static Operand temp(uint32_t id, const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::Temp;
    op.type = ty;
    op.id = id;
    return op;
  }

  static Operand local(uint32_t slot_id, SymbolId name,
                       const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::Local;
    op.type = ty;
    op.debug_name = name;
    op.id = slot_id;
    return op;
  }

  static Operand int_const(int32_t val, const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::IntConst;
    op.type = ty;
    op.int_val = val;
    return op;
  }

  static Operand bool_const(bool val, const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::BoolConst;
    op.type = ty;
    op.bool_val = val;
    return op;
  }

  static Operand char_const(char val, const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::CharConst;
    op.type = ty;
    op.char_val = val;
    return op;
  }

  static Operand string_const(SymbolId str_sym, const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::StringConst;
    op.type = ty;
    op.sym_id = str_sym;
    return op;
  }

  static Operand null_const(const SemType *ty) noexcept {
    Operand op;
    op.kind = OperandKind::NullConst;
    op.type = ty;
    return op;
  }

  static Operand func_sym(SymbolId sym, const SemType *sig) noexcept {
    Operand op;
    op.kind = OperandKind::FuncSymbol;
    op.type = sig;
    op.sym_id = sym;
    return op;
  }

  static Operand label(uint32_t label_id) noexcept {
    Operand op;
    op.kind = OperandKind::Label;
    op.id = label_id;
    return op;
  }
};
static_assert(std::is_trivially_copyable_v<Operand>);

/// Single Quadruple instruction: (op, arg1, arg2, result).
struct Quad {
  TacOp op{TacOp::Nop};
  bool is_library_call{false};
  uint32_t line{0};
  Operand arg1;
  Operand arg2;
  Operand result;
};
static_assert(std::is_trivially_copyable_v<Quad>);

/// Disambiguated local variable / parameter slot metadata retained for codegen.
struct TacLocalSlot {
  uint32_t slot_id{kInvalidSlot};
  SymbolId name{kInvalidSymbol};
  const SemType *type{nullptr};
  bool is_param{false};
  uint32_t scope_depth{0};
  SourceLocation decl_loc{};
};

/// Lowered TAC function (covers both named FnDef and hoisted LambdaExp).
struct TacFunction {
  SymbolId name{kInvalidSymbol};
  bool is_lambda{false};
  bool is_main{false};
  const SemType *signature{nullptr};
  std::vector<TacLocalSlot> locals;
  uint32_t next_temp_id{0};
  uint32_t next_label_id{0};
  std::vector<Quad> quads;
};

/// Complete TAC translation unit consumed by optimizer and LLVM IR emitter.
struct TacProgram {
  std::vector<const StructDesc *> structs;
  std::vector<TacFunction> functions;
};

} // namespace c0
