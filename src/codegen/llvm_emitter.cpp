#include "c0/codegen/llvm_emitter.h"

#include <cassert>
#include <cstdio>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace c0 {

namespace {

std::string format_llvm_bytes(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    if (c >= 0x20 && c <= 0x7e && c != '"' && c != '\\') {
      out.push_back(static_cast<char>(c));
    } else {
      char buf[5];
      std::snprintf(buf, sizeof(buf), "\\%02X", c);
      out.append(buf);
    }
  }
  out.append("\\00");
  return out;
}

class ModuleEmitter {
public:
  ModuleEmitter(const TacProgram &program, const SymbolTable &symbols,
                std::string_view source_filename)
      : program_(program), symbols_(symbols),
        source_filename_(source_filename.empty() ? "<input>"
                                                 : source_filename) {}

  void emit(std::ostream &os) {
    // 1. Collect deduplicated string literals and referenced library functions.
    collect_module_globals();

    // 2. Module header & DataLayout / triple
    os << "; ModuleID = 'c0c'\n";
    os << "source_filename = \"" << format_llvm_literal_inline(source_filename_)
       << "\"\n";
    os << "target triple = \"x86_64-pc-linux-gnu\"\n\n";

    // 3. Struct layout declarations
    for (const StructDesc *sd : program_.structs) {
      if (!sd) {
        continue;
      }
      os << "%struct." << symbols_.resolve(sd->name) << " = type { ";
      for (uint32_t i = 0; i < sd->field_count; ++i) {
        if (i > 0) {
          os << ", ";
        }
        os << llvm_type(sd->fields[i].type);
      }
      os << " }\n";
    }
    if (!program_.structs.empty()) {
      os << "\n";
    }

    // 4. String constants (file name first for c0_assert_fail)
    os << "@.str.file = private unnamed_addr constant ["
       << (source_filename_.size() + 1) << " x i8] c\""
       << format_llvm_bytes(source_filename_) << "\", align 1\n";
    for (std::size_t i = 0; i < string_literals_.size(); ++i) {
      const std::string_view sv = symbols_.resolve(string_literals_[i]);
      os << "@.str." << i << " = private unnamed_addr constant ["
         << (sv.size() + 1) << " x i8] c\"" << format_llvm_bytes(sv)
         << "\", align 1\n";
    }
    os << "\n";

    // 5. Core runtime declarations
    os << "declare ptr @c0_alloc(i32)\n";
    os << "declare ptr @c0_alloc_array(i32, i32)\n";
    os << "declare void @c0_abort(ptr)\n";
    os << "declare void @c0_assert_fail(ptr, i32)\n";
    os << "declare void @c0_error(ptr)\n";
    os << "declare void @c0_check_null(ptr)\n";
    os << "declare void @c0_check_bounds(ptr, i32)\n";
    os << "declare i32 @c0_div(i32, i32)\n";
    os << "declare i32 @c0_mod(i32, i32)\n";
    os << "declare i32 @c0_shl(i32, i32)\n";
    os << "declare i32 @c0_shr(i32, i32)\n";

    // Referenced C0 standard library functions (@c0_lib_<name>)
    for (const LibFnDecl &lib : lib_decls_) {
      os << "declare " << llvm_type(lib.sig ? lib.sig->return_type : nullptr)
         << " @c0_lib_" << symbols_.resolve(lib.sym) << "(";
      if (lib.sig && lib.sig->is_function()) {
        for (uint32_t i = 0; i < lib.sig->param_count; ++i) {
          if (i > 0) {
            os << ", ";
          }
          os << llvm_type(lib.sig->params[i]);
        }
      }
      os << ")\n";
    }
    os << "\n";

    // 6. Functions (named FnDef and internal hoisted Lambdas)
    for (const TacFunction &fn : program_.functions) {
      emit_function(fn, os);
    }
  }

private:
  struct LibFnDecl {
    SymbolId sym{kInvalidSymbol};
    const SemType *sig{nullptr};
  };

  const TacProgram &program_;
  const SymbolTable &symbols_;
  std::string_view source_filename_;

  // Dense SymbolId -> index+1 tables for strings and library functions
  std::vector<uint32_t> string_id_map_;
  std::vector<SymbolId> string_literals_;
  std::vector<uint8_t> lib_seen_;
  std::vector<LibFnDecl> lib_decls_;

  // Per-function state
  uint32_t reg_seq_{0};
  std::vector<uint32_t> temp_def_counts_;
  std::vector<uint8_t> temp_uses_alloca_;

  static std::string format_llvm_literal_inline(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
      if (c >= 0x20 && c <= 0x7e && c != '"' && c != '\\') {
        out.push_back(static_cast<char>(c));
      } else {
        char buf[5];
        std::snprintf(buf, sizeof(buf), "\\%02X", c);
        out.append(buf);
      }
    }
    return out;
  }

  std::string llvm_type(const SemType *ty) const {
    if (!ty) {
      return "ptr";
    }
    switch (ty->kind) {
    case SemTypeKind::Void:
      return "void";
    case SemTypeKind::Int:
      return "i32";
    case SemTypeKind::Bool:
    case SemTypeKind::Char:
      return "i8";
    case SemTypeKind::String:
    case SemTypeKind::Pointer:
    case SemTypeKind::Array:
    case SemTypeKind::Null:
    case SemTypeKind::Function:
      return "ptr";
    case SemTypeKind::Struct:
      return "%struct." +
             std::string(ty->struct_desc ? symbols_.resolve(ty->struct_desc->name)
                                         : "unknown");
    case SemTypeKind::Invalid:
      return "i32";
    }
    return "ptr";
  }

  std::string llvm_zero(const SemType *ty) const {
    if (!ty) {
      return "null";
    }
    switch (ty->kind) {
    case SemTypeKind::Int:
    case SemTypeKind::Bool:
    case SemTypeKind::Char:
      return "0";
    case SemTypeKind::String:
    case SemTypeKind::Pointer:
    case SemTypeKind::Array:
    case SemTypeKind::Null:
    case SemTypeKind::Function:
      return "null";
    case SemTypeKind::Struct:
      return "zeroinitializer";
    default:
      return "0";
    }
  }

  std::string mangle_fn_name(SymbolId sym, bool is_main, bool is_lambda,
                             bool is_library) const {
    if (is_library) {
      return "@c0_lib_" + std::string(symbols_.resolve(sym));
    }
    if (is_main) {
      return "@c0_main";
    }
    if (is_lambda) {
      return "@" + std::string(symbols_.resolve(sym));
    }
    return "@c0_fn_" + std::string(symbols_.resolve(sym));
  }

  uint32_t intern_string_literal(SymbolId sym) {
    if (sym >= string_id_map_.size()) {
      string_id_map_.resize(sym + 1, 0);
    }
    if (string_id_map_[sym] == 0) {
      string_literals_.push_back(sym);
      string_id_map_[sym] = static_cast<uint32_t>(string_literals_.size());
    }
    return string_id_map_[sym] - 1;
  }

  void record_lib_fn(SymbolId sym, const SemType *sig) {
    if (sym == kInvalidSymbol) {
      return;
    }
    if (sym >= lib_seen_.size()) {
      lib_seen_.resize(sym + 1, 0);
    }
    if (lib_seen_[sym] == 0) {
      lib_seen_[sym] = 1;
      lib_decls_.push_back(LibFnDecl{sym, sig});
    }
  }

  void collect_module_globals() {
    auto scan_op = [&](const Operand &op) {
      if (op.kind == OperandKind::StringConst && op.sym_id != kInvalidSymbol) {
        intern_string_literal(op.sym_id);
      }
    };
    for (const TacFunction &fn : program_.functions) {
      for (const Quad &q : fn.quads) {
        scan_op(q.arg1);
        scan_op(q.arg2);
        scan_op(q.result);
        if ((q.op == TacOp::Call || q.op == TacOp::AddrOfFn) &&
            q.is_library_call && q.arg1.kind == OperandKind::FuncSymbol) {
          record_lib_fn(q.arg1.sym_id, q.arg1.type);
        }
      }
    }
  }

  std::string fresh_reg() { return "%r." + std::to_string(reg_seq_++); }

  static bool writes_result_var(const Quad &q) noexcept {
    return q.op != TacOp::Store && q.op != TacOp::Label &&
           q.op != TacOp::Jump && q.op != TacOp::BranchIfTrue &&
           q.op != TacOp::BranchIfFalse && q.op != TacOp::Nop &&
           (q.result.kind == OperandKind::Temp ||
            q.result.kind == OperandKind::Local);
  }

  // Load an operand into an SSA register/literal string suitable as an
  // instruction input.
  std::string load_value(const Operand &op, const SemType *fallback_ty,
                         std::ostream &os) {
    const SemType *ty = op.type ? op.type : fallback_ty;
    switch (op.kind) {
    case OperandKind::IntConst:
      return std::to_string(op.int_val);
    case OperandKind::BoolConst:
      return op.bool_val ? "1" : "0";
    case OperandKind::CharConst:
      return std::to_string(static_cast<unsigned int>(
          static_cast<unsigned char>(op.char_val)));
    case OperandKind::StringConst: {
      const uint32_t id = intern_string_literal(op.sym_id);
      return "@.str." + std::to_string(id);
    }
    case OperandKind::NullConst:
      return "null";
    case OperandKind::Local: {
      std::string r = fresh_reg();
      os << "  " << r << " = load " << llvm_type(ty) << ", ptr %local." << op.id
         << "\n";
      return r;
    }
    case OperandKind::Temp: {
      if (op.id < temp_uses_alloca_.size() && temp_uses_alloca_[op.id]) {
        std::string r = fresh_reg();
        os << "  " << r << " = load " << llvm_type(ty) << ", ptr %tmp.addr."
           << op.id << "\n";
        return r;
      }
      return "%t." + std::to_string(op.id);
    }
    case OperandKind::None:
      return llvm_zero(ty);
    case OperandKind::FuncSymbol:
    case OperandKind::Label:
      assert(false && "unexpected operand kind in load_value");
      return "0";
    }
    return "0";
  }

  void store_result(const Operand &dst, const std::string &ssa_val,
                    const SemType *fallback_ty, std::ostream &os) {
    const SemType *ty = dst.type ? dst.type : fallback_ty;
    if (dst.kind == OperandKind::Local) {
      os << "  store " << llvm_type(ty) << " " << ssa_val << ", ptr %local."
         << dst.id << "\n";
    } else if (dst.kind == OperandKind::Temp) {
      if (dst.id < temp_uses_alloca_.size() && temp_uses_alloca_[dst.id]) {
        os << "  store " << llvm_type(ty) << " " << ssa_val << ", ptr %tmp.addr."
           << dst.id << "\n";
      } else {
        // Bind single-def SSA register directly if produced via Copy/expr
        // Note: arithmetic/call callers emit direct `%t.<id> = ...` when
        // possible, whereas Copy into single-def temp uses bit-preserving op.
        const std::string l_ty = llvm_type(ty);
        if (ty && (ty->is_int() || ty->is_bool() || ty->is_char())) {
          os << "  %t." << dst.id << " = add " << l_ty << " " << ssa_val
             << ", 0\n";
        } else {
          os << "  %t." << dst.id << " = getelementptr i8, ptr " << ssa_val
             << ", i64 0\n";
        }
      }
    }
  }

  // Returns target SSA register name when instruction can define single-def
  // Temp directly, else returns a fresh helper reg.
  std::string begin_def_reg(const Operand &dst, bool &direct_ssa_temp) {
    if (dst.kind == OperandKind::Temp &&
        !(dst.id < temp_uses_alloca_.size() && temp_uses_alloca_[dst.id])) {
      direct_ssa_temp = true;
      return "%t." + std::to_string(dst.id);
    }
    direct_ssa_temp = false;
    return fresh_reg();
  }

  void finish_def(const Operand &dst, const std::string &reg, bool direct,
                  const SemType *fallback_ty, std::ostream &os) {
    if (!direct && (dst.kind == OperandKind::Local ||
                    dst.kind == OperandKind::Temp)) {
      store_result(dst, reg, fallback_ty, os);
    }
  }

  std::string emit_sizeof_i32(const SemType *ty, std::ostream &os) {
    const std::string gep = fresh_reg();
    const std::string sz = fresh_reg();
    os << "  " << gep << " = getelementptr " << llvm_type(ty)
       << ", ptr null, i32 1\n";
    os << "  " << sz << " = ptrtoint ptr " << gep << " to i32\n";
    return sz;
  }

  static std::vector<uint8_t> compute_reachable_quads(const TacFunction &fn) {
    std::vector<uint8_t> keep(fn.quads.size(), 0);
    if (fn.quads.empty()) {
      return keep;
    }

    struct Block {
      std::size_t begin{0};
      std::size_t end{0};
      bool ends_jump{false};
      bool ends_branch{false};
      bool ends_noreturn{false};
      uint32_t target{0};
    };

    std::vector<Block> blocks;
    std::vector<uint32_t> label_blk(fn.next_label_id, UINT32_MAX);
    std::size_t idx = 0;
    while (idx < fn.quads.size()) {
      Block b;
      b.begin = idx;
      if (fn.quads[idx].op == TacOp::Label) {
        if (fn.quads[idx].result.id < label_blk.size()) {
          label_blk[fn.quads[idx].result.id] = static_cast<uint32_t>(blocks.size());
        }
        ++idx;
      }
      while (idx < fn.quads.size() && fn.quads[idx].op != TacOp::Label) {
        const Quad &q = fn.quads[idx++];
        if (q.op == TacOp::Jump) {
          b.ends_jump = true;
          b.target = q.result.id;
          break;
        }
        if (q.op == TacOp::BranchIfTrue || q.op == TacOp::BranchIfFalse) {
          b.ends_branch = true;
          b.target = q.result.id;
          break;
        }
        if (q.op == TacOp::Return || q.op == TacOp::Error) {
          b.ends_noreturn = true;
          break;
        }
      }
      b.end = idx;
      if (b.ends_jump || b.ends_noreturn) {
        while (idx < fn.quads.size() && fn.quads[idx].op != TacOp::Label) {
          ++idx;
        }
      }
      blocks.push_back(b);
    }

    std::vector<uint8_t> blk_vis(blocks.size(), 0);
    std::vector<uint32_t> q_wl;
    blk_vis[0] = 1;
    q_wl.push_back(0);
    for (std::size_t wi = 0; wi < q_wl.size(); ++wi) {
      const uint32_t bi = q_wl[wi];
      const Block &b = blocks[bi];
      auto mark = [&](uint32_t succ) {
        if (succ < blocks.size() && !blk_vis[succ]) {
          blk_vis[succ] = 1;
          q_wl.push_back(succ);
        }
      };
      if (b.ends_jump) {
        if (b.target < label_blk.size()) {
          mark(label_blk[b.target]);
        }
      } else if (b.ends_branch) {
        if (b.target < label_blk.size()) {
          mark(label_blk[b.target]);
        }
        mark(bi + 1);
      } else if (!b.ends_noreturn) {
        mark(bi + 1);
      }
    }

    for (std::size_t bi = 0; bi < blocks.size(); ++bi) {
      if (blk_vis[bi]) {
        for (std::size_t k = blocks[bi].begin; k < blocks[bi].end; ++k) {
          keep[k] = 1;
        }
      }
    }
    return keep;
  }

  void emit_function(const TacFunction &fn, std::ostream &os) {
    reg_seq_ = 0;
    const std::vector<uint8_t> reachable = compute_reachable_quads(fn);

    // Pre-pass: count definitions per Temp to select Hybrid SSA vs alloca.
    temp_def_counts_.assign(fn.next_temp_id, 0);
    temp_uses_alloca_.assign(fn.next_temp_id, 0);
    std::vector<const SemType *> temp_types(fn.next_temp_id, nullptr);
    for (std::size_t qi = 0; qi < fn.quads.size(); ++qi) {
      if (!reachable[qi]) {
        continue;
      }
      const Quad &q = fn.quads[qi];
      if (writes_result_var(q) && q.result.kind == OperandKind::Temp &&
          q.result.id < temp_def_counts_.size()) {
        ++temp_def_counts_[q.result.id];
        if (q.result.type != nullptr) {
          temp_types[q.result.id] = q.result.type;
        }
      }
    }
    for (uint32_t i = 0; i < fn.next_temp_id; ++i) {
      if (temp_def_counts_[i] != 1) {
        temp_uses_alloca_[i] = 1;
      }
    }

    const SemType *ret_ty =
        (fn.signature && fn.signature->is_function()) ? fn.signature->return_type
                                                      : nullptr;
    const std::string fn_sym =
        mangle_fn_name(fn.name, fn.is_main, fn.is_lambda, false);

    os << "define " << (fn.is_lambda ? "internal " : "") << llvm_type(ret_ty)
       << " " << fn_sym << "(";

    std::vector<const TacLocalSlot *> params;
    for (const TacLocalSlot &slot : fn.locals) {
      if (slot.is_param) {
        params.push_back(&slot);
      }
    }
    for (std::size_t i = 0; i < params.size(); ++i) {
      if (i > 0) {
        os << ", ";
      }
      os << llvm_type(params[i]->type) << " %arg." << i;
    }
    os << ") {\n";
    os << "entry:\n";

    // Entry-block allocas for all Local slots (params + locals)
    for (uint32_t slot_id = 0; slot_id < fn.locals.size(); ++slot_id) {
      const TacLocalSlot &slot = fn.locals[slot_id];
      const std::string ty = llvm_type(slot.type);
      os << "  %local." << slot_id << " = alloca " << ty << "\n";
    }
    // Entry-block allocas for multi-def Temps (&& / || / ?: joins)
    for (uint32_t tid = 0; tid < fn.next_temp_id; ++tid) {
      if (temp_uses_alloca_[tid] && temp_types[tid] != nullptr) {
        os << "  %tmp.addr." << tid << " = alloca "
           << llvm_type(temp_types[tid]) << "\n";
        os << "  store " << llvm_type(temp_types[tid]) << " "
           << llvm_zero(temp_types[tid]) << ", ptr %tmp.addr." << tid << "\n";
      }
    }

    // Store parameter values and zero-initialize non-param locals
    uint32_t param_idx = 0;
    for (uint32_t slot_id = 0; slot_id < fn.locals.size(); ++slot_id) {
      const TacLocalSlot &slot = fn.locals[slot_id];
      const std::string ty = llvm_type(slot.type);
      if (slot.is_param) {
        os << "  store " << ty << " %arg." << param_idx++ << ", ptr %local."
           << slot_id << "\n";
      } else {
        os << "  store " << ty << " " << llvm_zero(slot.type) << ", ptr %local."
           << slot_id << "\n";
      }
    }

    bool block_terminated = false;
    std::vector<Operand> pending_params;

    for (std::size_t qi = 0; qi < fn.quads.size(); ++qi) {
      if (!reachable[qi]) {
        continue;
      }
      const Quad &q = fn.quads[qi];
      if (q.op == TacOp::Label) {
        if (!block_terminated) {
          os << "  br label %L" << q.result.id << "\n";
        }
        os << "L" << q.result.id << ":\n";
        block_terminated = false;
        continue;
      }

      if (block_terminated || q.op == TacOp::Nop) {
        continue;
      }

      switch (q.op) {
      case TacOp::Nop:
      case TacOp::Label:
        break;

      case TacOp::Copy: {
        const std::string v = load_value(q.arg1, q.result.type, os);
        store_result(q.result, v, q.arg1.type, os);
        break;
      }

      case TacOp::Add:
      case TacOp::Sub:
      case TacOp::Mul:
      case TacOp::BitAnd:
      case TacOp::BitXor:
      case TacOp::BitOr: {
        const std::string lhs = load_value(q.arg1, q.result.type, os);
        const std::string rhs = load_value(q.arg2, q.result.type, os);
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        const char *mnemonic = "add";
        switch (q.op) {
        case TacOp::Add:
          mnemonic = "add";
          break;
        case TacOp::Sub:
          mnemonic = "sub";
          break;
        case TacOp::Mul:
          mnemonic = "mul";
          break;
        case TacOp::BitAnd:
          mnemonic = "and";
          break;
        case TacOp::BitXor:
          mnemonic = "xor";
          break;
        case TacOp::BitOr:
          mnemonic = "or";
          break;
        default:
          break;
        }
        os << "  " << out << " = " << mnemonic << " i32 " << lhs << ", " << rhs
           << "\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::Div:
      case TacOp::Mod:
      case TacOp::Shl:
      case TacOp::Shr: {
        const std::string lhs = load_value(q.arg1, q.result.type, os);
        const std::string rhs = load_value(q.arg2, q.result.type, os);
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        const char *rt = "@c0_div";
        if (q.op == TacOp::Mod) {
          rt = "@c0_mod";
        } else if (q.op == TacOp::Shl) {
          rt = "@c0_shl";
        } else if (q.op == TacOp::Shr) {
          rt = "@c0_shr";
        }
        os << "  " << out << " = call i32 " << rt << "(i32 " << lhs << ", i32 "
           << rhs << ")\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::Eq:
      case TacOp::Ne:
      case TacOp::Lt:
      case TacOp::Le:
      case TacOp::Gt:
      case TacOp::Ge: {
        const SemType *op_ty = q.arg1.type ? q.arg1.type : q.arg2.type;
        const std::string cmp_llvm_ty = llvm_type(op_ty);
        const std::string lhs = load_value(q.arg1, op_ty, os);
        const std::string rhs = load_value(q.arg2, op_ty, os);
        const std::string cond_reg = fresh_reg();
        const bool is_char = op_ty && op_ty->is_char();
        const char *pred = "eq";
        switch (q.op) {
        case TacOp::Eq:
          pred = "eq";
          break;
        case TacOp::Ne:
          pred = "ne";
          break;
        case TacOp::Lt:
          pred = is_char ? "ult" : "slt";
          break;
        case TacOp::Le:
          pred = is_char ? "ule" : "sle";
          break;
        case TacOp::Gt:
          pred = is_char ? "ugt" : "sgt";
          break;
        case TacOp::Ge:
          pred = is_char ? "uge" : "sge";
          break;
        default:
          break;
        }
        os << "  " << cond_reg << " = icmp " << pred << " " << cmp_llvm_ty << " "
           << lhs << ", " << rhs << "\n";
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = zext i1 " << cond_reg << " to i8\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::Neg: {
        const std::string val = load_value(q.arg1, q.result.type, os);
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = sub i32 0, " << val << "\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::BitNot: {
        const std::string val = load_value(q.arg1, q.result.type, os);
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = xor i32 " << val << ", -1\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::LogNot: {
        const std::string val = load_value(q.arg1, q.result.type, os);
        const std::string cmp = fresh_reg();
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << cmp << " = icmp eq i8 " << val << ", 0\n";
        os << "  " << out << " = zext i1 " << cmp << " to i8\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::AddrOfFn: {
        const std::string target = mangle_fn_name(
            q.arg1.sym_id, false, false, q.is_library_call);
        // Note: __c0_lambda_N already starts with __c0_lambda_; if someone
        // takes &user_fn, wait - check if lambdas also come here:
        const std::string_view raw_name = symbols_.resolve(q.arg1.sym_id);
        std::string actual_target = target;
        if (!q.is_library_call) {
          if (raw_name == "main") {
            actual_target = "@c0_main";
          } else if (raw_name.rfind("__c0_lambda_", 0) == 0) {
            actual_target = "@" + std::string(raw_name);
          }
        }
        store_result(q.result, actual_target, q.result.type, os);
        break;
      }

      case TacOp::Alloc: {
        const SemType *elem_ty =
            (q.result.type && q.result.type->elem) ? q.result.type->elem
                                                   : nullptr;
        const std::string sz = emit_sizeof_i32(elem_ty, os);
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = call ptr @c0_alloc(i32 " << sz << ")\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::AllocArray: {
        const SemType *elem_ty =
            (q.result.type && q.result.type->elem) ? q.result.type->elem
                                                   : nullptr;
        const std::string sz = emit_sizeof_i32(elem_ty, os);
        const std::string cnt = load_value(q.arg1, nullptr, os);
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = call ptr @c0_alloc_array(i32 " << sz
           << ", i32 " << cnt << ")\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::Load: {
        const std::string addr = load_value(q.arg1, nullptr, os);
        os << "  call void @c0_check_null(ptr " << addr << ")\n";
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = load " << llvm_type(q.result.type) << ", ptr "
           << addr << "\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::Store: {
        const std::string addr = load_value(q.result, nullptr, os);
        const SemType *val_ty = q.arg1.type
                                    ? q.arg1.type
                                    : (q.result.type ? q.result.type->elem
                                                     : nullptr);
        const std::string val = load_value(q.arg1, val_ty, os);
        os << "  call void @c0_check_null(ptr " << addr << ")\n";
        os << "  store " << llvm_type(val_ty) << " " << val << ", ptr " << addr
           << "\n";
        break;
      }

      case TacOp::FieldAddr: {
        const std::string base = load_value(q.arg1, nullptr, os);
        const SemType *struct_ty =
            (q.arg1.type && q.arg1.type->is_pointer()) ? q.arg1.type->elem
                                                       : q.arg1.type;
        os << "  call void @c0_check_null(ptr " << base << ")\n";
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << out << " = getelementptr inbounds " << llvm_type(struct_ty)
           << ", ptr " << base << ", i32 0, i32 " << q.arg2.int_val << "\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::IndexAddr: {
        const std::string arr = load_value(q.arg1, nullptr, os);
        const std::string idx = load_value(q.arg2, nullptr, os);
        const SemType *elem_ty =
            (q.arg1.type && q.arg1.type->is_array())
                ? q.arg1.type->elem
                : (q.result.type ? q.result.type->elem : nullptr);
        os << "  call void @c0_check_bounds(ptr " << arr << ", i32 " << idx
           << ")\n";
        const std::string data = fresh_reg();
        const std::string idx64 = fresh_reg();
        bool direct = false;
        const std::string out = begin_def_reg(q.result, direct);
        os << "  " << data << " = getelementptr inbounds i8, ptr " << arr
           << ", i64 16\n";
        os << "  " << idx64 << " = sext i32 " << idx << " to i64\n";
        os << "  " << out << " = getelementptr inbounds " << llvm_type(elem_ty)
           << ", ptr " << data << ", i64 " << idx64 << "\n";
        finish_def(q.result, out, direct, q.result.type, os);
        break;
      }

      case TacOp::Jump:
        os << "  br label %L" << q.result.id << "\n";
        block_terminated = true;
        break;

      case TacOp::BranchIfTrue:
      case TacOp::BranchIfFalse: {
        const std::string val = load_value(q.arg1, nullptr, os);
        const std::string cond_i1 = fresh_reg();
        const uint32_t fall_id = reg_seq_++;
        os << "  " << cond_i1 << " = icmp ne i8 " << val << ", 0\n";
        if (q.op == TacOp::BranchIfTrue) {
          os << "  br i1 " << cond_i1 << ", label %L" << q.result.id
             << ", label %fall." << fall_id << "\n";
        } else {
          os << "  br i1 " << cond_i1 << ", label %fall." << fall_id
             << ", label %L" << q.result.id << "\n";
        }
        os << "fall." << fall_id << ":\n";
        break;
      }

      case TacOp::Param:
        pending_params.push_back(q.arg1);
        break;

      case TacOp::Call:
      case TacOp::CallIndirect: {
        const std::size_t argc =
            q.arg2.kind == OperandKind::IntConst && q.arg2.int_val > 0
                ? static_cast<std::size_t>(q.arg2.int_val)
                : 0;
        const std::size_t base_idx =
            pending_params.size() >= argc ? pending_params.size() - argc : 0;

        const SemType *sig = nullptr;
        std::string callee_str;
        if (q.op == TacOp::Call) {
          sig = q.arg1.type;
          const std::string_view raw = symbols_.resolve(q.arg1.sym_id);
          if (q.is_library_call) {
            callee_str = "@c0_lib_" + std::string(raw);
          } else if (raw == "main") {
            callee_str = "@c0_main";
          } else if (raw.rfind("__c0_lambda_", 0) == 0) {
            callee_str = "@" + std::string(raw);
          } else {
            callee_str = "@c0_fn_" + std::string(raw);
          }
        } else {
          sig = (q.arg1.type && q.arg1.type->is_pointer()) ? q.arg1.type->elem
                                                           : q.arg1.type;
          callee_str = load_value(q.arg1, nullptr, os);
          os << "  call void @c0_check_null(ptr " << callee_str << ")\n";
        }

        std::vector<std::string> arg_regs;
        std::vector<std::string> arg_tys;
        arg_regs.reserve(argc);
        arg_tys.reserve(argc);
        for (std::size_t i = 0; i < argc; ++i) {
          const Operand &arg = pending_params[base_idx + i];
          const SemType *param_ty =
              (sig && sig->is_function() && i < sig->param_count)
                  ? sig->params[i]
                  : arg.type;
          arg_tys.push_back(llvm_type(param_ty));
          arg_regs.push_back(load_value(arg, param_ty, os));
        }
        pending_params.resize(base_idx);

        const SemType *call_ret =
            (sig && sig->is_function()) ? sig->return_type : q.result.type;
        const bool is_void = call_ret && call_ret->is_void();
        const bool has_result = !is_void && !q.result.is_none();

        bool direct = false;
        std::string out;
        if (has_result) {
          out = begin_def_reg(q.result, direct);
        }

        os << "  ";
        if (has_result) {
          os << out << " = ";
        }
        os << "call " << llvm_type(call_ret) << " " << callee_str << "(";
        for (std::size_t i = 0; i < argc; ++i) {
          if (i > 0) {
            os << ", ";
          }
          os << arg_tys[i] << " " << arg_regs[i];
        }
        os << ")\n";

        if (has_result) {
          finish_def(q.result, out, direct, call_ret, os);
        }
        break;
      }

      case TacOp::Return:
        if (!q.arg1.is_none() && ret_ty && !ret_ty->is_void()) {
          const std::string v = load_value(q.arg1, ret_ty, os);
          os << "  ret " << llvm_type(ret_ty) << " " << v << "\n";
        } else {
          os << "  ret void\n";
        }
        block_terminated = true;
        break;

      case TacOp::Assert: {
        const std::string cond_val = load_value(q.arg1, nullptr, os);
        const std::string cond_i1 = fresh_reg();
        const uint32_t seq = reg_seq_++;
        os << "  " << cond_i1 << " = icmp ne i8 " << cond_val << ", 0\n";
        os << "  br i1 " << cond_i1 << ", label %assert_ok." << seq
           << ", label %assert_fail." << seq << "\n";
        os << "assert_fail." << seq << ":\n";
        os << "  call void @c0_assert_fail(ptr @.str.file, i32 "
           << q.arg2.int_val << ")\n";
        os << "  unreachable\n";
        os << "assert_ok." << seq << ":\n";
        break;
      }

      case TacOp::Error: {
        const std::string msg = load_value(q.arg1, nullptr, os);
        os << "  call void @c0_error(ptr " << msg << ")\n";
        os << "  unreachable\n";
        block_terminated = true;
        break;
      }
      }
    }

    if (!block_terminated) {
      if (ret_ty && ret_ty->is_void()) {
        os << "  ret void\n";
      } else {
        os << "  unreachable\n";
      }
    }

    os << "}\n\n";
  }
};

} // namespace

void emit_llvm_ir(const TacProgram &program, const SymbolTable &symbols,
                  std::string_view source_filename, std::ostream &os) {
  ModuleEmitter emitter(program, symbols, source_filename);
  emitter.emit(os);
}

} // namespace c0
