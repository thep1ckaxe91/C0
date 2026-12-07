#pragma once

#include "c0/ir/tac.h"
#include "c0/memory/symbol_table.h"
#include <iosfwd>

namespace c0 {

/// Emit human-readable Dragon-Book TAC quadruples for the entire program.
void emit_tac(const TacProgram &program, const SymbolTable &symbols,
              std::ostream &os);

} // namespace c0
