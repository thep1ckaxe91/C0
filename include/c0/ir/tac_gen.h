#pragma once

#include "c0/ast.h"
#include "c0/ir/tac.h"
#include "c0/memory/symbol_table.h"
#include "c0/typecheck/type_context.h"

namespace c0 {

/// Lower a typechecked Program AST into Dragon-Book TAC quadruples.
TacProgram generate_tac(const Program &program, SymbolTable &symbols,
                        TypeContext &types);

} // namespace c0
