#include "c0/ir/tac_printer.h"

#include <cstdio>
#include <ostream>
#include <string>
#include <string_view>

namespace c0 {

namespace {

void write_escaped_char(std::ostream &os, unsigned char c) {
  switch (c) {
  case '\n':
    os << "\\n";
    break;
  case '\t':
    os << "\\t";
    break;
  case '\v':
    os << "\\v";
    break;
  case '\b':
    os << "\\b";
    break;
  case '\r':
    os << "\\r";
    break;
  case '\f':
    os << "\\f";
    break;
  case '\a':
    os << "\\a";
    break;
  case '\\':
    os << "\\\\";
    break;
  case '\'':
    os << "\\'";
    break;
  case '"':
    os << "\\\"";
    break;
  case '\0':
    os << "\\0";
    break;
  default:
    if (c < 0x20 || c >= 0x7f) {
      char buf[5];
      std::snprintf(buf, sizeof(buf), "\\x%02x", c);
      os << buf;
    } else {
      os << static_cast<char>(c);
    }
    break;
  }
}

void write_type(std::ostream &os, const SemType *ty,
                const SymbolTable &symbols) {
  if (!ty) {
    os << "<unknown>";
    return;
  }
  switch (ty->kind) {
  case SemTypeKind::Invalid:
    os << "<invalid>";
    return;
  case SemTypeKind::Null:
    os << "null";
    return;
  case SemTypeKind::Void:
    os << "void";
    return;
  case SemTypeKind::Int:
    os << "int";
    return;
  case SemTypeKind::Bool:
    os << "bool";
    return;
  case SemTypeKind::Char:
    os << "char";
    return;
  case SemTypeKind::String:
    os << "string";
    return;
  case SemTypeKind::Pointer:
    if (ty->elem && ty->elem->is_function()) {
      os << "(";
      write_type(os, ty->elem, symbols);
      os << ")*";
    } else {
      write_type(os, ty->elem, symbols);
      os << "*";
    }
    return;
  case SemTypeKind::Array:
    write_type(os, ty->elem, symbols);
    os << "[]";
    return;
  case SemTypeKind::Struct:
    os << "struct "
       << (ty->struct_desc ? symbols.resolve(ty->struct_desc->name) : "?");
    return;
  case SemTypeKind::Function:
    os << "(";
    for (uint32_t i = 0; i < ty->param_count; ++i) {
      if (i > 0) {
        os << ", ";
      }
      write_type(os, ty->params[i], symbols);
    }
    os << ") -> ";
    write_type(os, ty->return_type, symbols);
    return;
  }
}

void write_operand(std::ostream &os, const Operand &op,
                   const SymbolTable &symbols) {
  switch (op.kind) {
  case OperandKind::None:
    os << "_";
    return;
  case OperandKind::Temp:
    os << "t" << op.id;
    return;
  case OperandKind::Local:
    os << "$" << op.id;
    if (op.debug_name != kInvalidSymbol) {
      os << "(" << symbols.resolve(op.debug_name) << ")";
    }
    return;
  case OperandKind::IntConst:
    os << op.int_val;
    return;
  case OperandKind::BoolConst:
    os << (op.bool_val ? "true" : "false");
    return;
  case OperandKind::CharConst:
    os << "'";
    write_escaped_char(os, static_cast<unsigned char>(op.char_val));
    os << "'";
    return;
  case OperandKind::StringConst: {
    os << "\"";
    const std::string_view sv = symbols.resolve(op.sym_id);
    for (unsigned char c : sv) {
      write_escaped_char(os, c);
    }
    os << "\"";
    return;
  }
  case OperandKind::NullConst:
    os << "NULL";
    return;
  case OperandKind::FuncSymbol:
    os << "@" << symbols.resolve(op.sym_id);
    return;
  case OperandKind::Label:
    os << "L" << op.id;
    return;
  }
}

const char *binop_symbol(TacOp op) noexcept {
  switch (op) {
  case TacOp::Add:
    return "+";
  case TacOp::Sub:
    return "-";
  case TacOp::Mul:
    return "*";
  case TacOp::Div:
    return "/";
  case TacOp::Mod:
    return "%";
  case TacOp::Shl:
    return "<<";
  case TacOp::Shr:
    return ">>";
  case TacOp::BitAnd:
    return "&";
  case TacOp::BitXor:
    return "^";
  case TacOp::BitOr:
    return "|";
  case TacOp::Eq:
    return "==";
  case TacOp::Ne:
    return "!=";
  case TacOp::Lt:
    return "<";
  case TacOp::Le:
    return "<=";
  case TacOp::Gt:
    return ">";
  case TacOp::Ge:
    return ">=";
  default:
    return "?";
  }
}

void write_quad(std::ostream &os, const Quad &q, const SymbolTable &symbols) {
  if (q.op == TacOp::Label) {
    write_operand(os, q.result, symbols);
    os << ":\n";
    return;
  }

  os << "  ";
  switch (q.op) {
  case TacOp::Nop:
    os << "nop\n";
    return;
  case TacOp::Copy:
    write_operand(os, q.result, symbols);
    os << " = ";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;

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
    write_operand(os, q.result, symbols);
    os << " = ";
    write_operand(os, q.arg1, symbols);
    os << " " << binop_symbol(q.op) << " ";
    write_operand(os, q.arg2, symbols);
    os << "\n";
    return;

  case TacOp::Neg:
    write_operand(os, q.result, symbols);
    os << " = -";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  case TacOp::BitNot:
    write_operand(os, q.result, symbols);
    os << " = ~";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  case TacOp::LogNot:
    write_operand(os, q.result, symbols);
    os << " = !";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  case TacOp::AddrOfFn:
    write_operand(os, q.result, symbols);
    os << " = &" << (q.is_library_call ? "[lib] " : "");
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;

  case TacOp::Alloc:
    write_operand(os, q.result, symbols);
    os << " = alloc(";
    if (q.result.type && q.result.type->elem) {
      write_type(os, q.result.type->elem, symbols);
    }
    os << ")\n";
    return;
  case TacOp::AllocArray:
    write_operand(os, q.result, symbols);
    os << " = alloc_array(";
    if (q.result.type && q.result.type->elem) {
      write_type(os, q.result.type->elem, symbols);
    }
    os << ", ";
    write_operand(os, q.arg1, symbols);
    os << ")\n";
    return;
  case TacOp::Load:
    write_operand(os, q.result, symbols);
    os << " = *";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  case TacOp::Store:
    os << "*";
    write_operand(os, q.result, symbols);
    os << " = ";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  case TacOp::FieldAddr:
    write_operand(os, q.result, symbols);
    os << " = &(";
    write_operand(os, q.arg1, symbols);
    os << "->field[" << q.arg2.int_val << "])\n";
    return;
  case TacOp::IndexAddr:
    write_operand(os, q.result, symbols);
    os << " = &(";
    write_operand(os, q.arg1, symbols);
    os << "[";
    write_operand(os, q.arg2, symbols);
    os << "])\n";
    return;

  case TacOp::Label:
    return;
  case TacOp::Jump:
    os << "goto ";
    write_operand(os, q.result, symbols);
    os << "\n";
    return;
  case TacOp::BranchIfTrue:
    os << "if ";
    write_operand(os, q.arg1, symbols);
    os << " goto ";
    write_operand(os, q.result, symbols);
    os << "\n";
    return;
  case TacOp::BranchIfFalse:
    os << "ifFalse ";
    write_operand(os, q.arg1, symbols);
    os << " goto ";
    write_operand(os, q.result, symbols);
    os << "\n";
    return;

  case TacOp::Param:
    os << "param ";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  case TacOp::Call:
    if (!q.result.is_none()) {
      write_operand(os, q.result, symbols);
      os << " = ";
    }
    os << "call " << (q.is_library_call ? "[lib] " : "");
    write_operand(os, q.arg1, symbols);
    os << ", " << q.arg2.int_val << "\n";
    return;
  case TacOp::CallIndirect:
    if (!q.result.is_none()) {
      write_operand(os, q.result, symbols);
      os << " = ";
    }
    os << "call_indirect ";
    write_operand(os, q.arg1, symbols);
    os << ", " << q.arg2.int_val << "\n";
    return;
  case TacOp::Return:
    os << "return";
    if (!q.arg1.is_none()) {
      os << " ";
      write_operand(os, q.arg1, symbols);
    }
    os << "\n";
    return;
  case TacOp::Assert:
    os << "assert ";
    write_operand(os, q.arg1, symbols);
    os << " ; line " << q.arg2.int_val << "\n";
    return;
  case TacOp::Error:
    os << "error ";
    write_operand(os, q.arg1, symbols);
    os << "\n";
    return;
  }
}

} // namespace

void emit_tac(const TacProgram &program, const SymbolTable &symbols,
              std::ostream &os) {
  for (const StructDesc *sd : program.structs) {
    if (!sd) {
      continue;
    }
    os << "struct " << symbols.resolve(sd->name) << " {\n";
    for (uint32_t i = 0; i < sd->field_count; ++i) {
      const StructFieldDesc &fld = sd->fields[i];
      os << "  [" << fld.index << "] ";
      write_type(os, fld.type, symbols);
      os << " " << symbols.resolve(fld.name) << ";\n";
    }
    os << "}\n\n";
  }

  for (const TacFunction &fn : program.functions) {
    os << (fn.is_lambda ? "lambda " : "function ")
       << symbols.resolve(fn.name) << "(";
    uint32_t param_count = 0;
    for (const TacLocalSlot &slot : fn.locals) {
      if (!slot.is_param) {
        continue;
      }
      if (param_count++ > 0) {
        os << ", ";
      }
      write_type(os, slot.type, symbols);
      os << " $" << slot.slot_id;
      if (slot.name != kInvalidSymbol) {
        os << "(" << symbols.resolve(slot.name) << ")";
      }
    }
    os << ") -> ";
    if (fn.signature && fn.signature->is_function()) {
      write_type(os, fn.signature->return_type, symbols);
    } else {
      os << "<unknown>";
    }
    os << ":\n";

    if (!fn.locals.empty()) {
      os << "  ; slots:";
      for (const TacLocalSlot &slot : fn.locals) {
        if (slot.slot_id == kInvalidSlot) {
          continue;
        }
        os << " $" << slot.slot_id;
        if (slot.name != kInvalidSymbol) {
          os << ":" << symbols.resolve(slot.name);
        }
        os << "(";
        write_type(os, slot.type, symbols);
        os << (slot.is_param ? ",param)" : ")");
      }
      os << "\n";
    }

    for (const Quad &q : fn.quads) {
      write_quad(os, q, symbols);
    }
    os << "\n";
  }
}

} // namespace c0
