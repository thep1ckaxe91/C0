#pragma once

#include "c0/ir/tac.h"
#include <cstdint>

namespace c0 {

struct TacOptStats {
  uint32_t quads_before{0};
  uint32_t quads_after{0};
  uint32_t folded_constants{0};
  uint32_t algebraic_simplifications{0};
  uint32_t propagated_values{0};
  uint32_t simplified_branches{0};
  uint32_t eliminated_dead_quads{0};
  uint32_t eliminated_dead_blocks{0};
  uint32_t iterations{0};
};

/// Run fixed-point intra-procedural TAC optimizations while preserving all C0
/// trapping semantics (division/modulo by zero or INT32_MIN/-1, out-of-range
/// shifts, null dereference, bounds checks, assert, error, and call side effects).
TacOptStats optimize_tac(TacProgram &program);

} // namespace c0
