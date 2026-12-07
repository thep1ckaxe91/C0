#pragma once

#include "c0/ir/tac.h"
#include "c0/memory/symbol_table.h"
#include <iosfwd>
#include <string_view>

namespace c0 {

/// Emit LLVM 23 (opaque-pointer) textual IR matching the runtime ABI in
/// runtime/c0_runtime.h.
void emit_llvm_ir(const TacProgram &program, const SymbolTable &symbols,
                  std::string_view source_filename, std::ostream &os);

} // namespace c0
