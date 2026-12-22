// Everything the hooks in the translated game code call (scripts/apply_hooks.py).
#pragma once

#include "free_look.hpp"
#include "high_rate.hpp"
#include "projection.hpp"

namespace ggb {

// The game waits for the next refresh in a two-instruction loop that reads a flag
// (0x002A9540), 7 cycles per turn. Only an interrupt clears it, and those come when
// the budget runs out. So all whole turns can be taken at once, with the same end.
inline void wait_for_refresh(const std::uint8_t *ram, std::int64_t budget, auto &&set) {
    std::uint32_t waiting;
    std::memcpy(&waiting, ram + 0x002A9540u, sizeof waiting);
    if (waiting && budget >= 7) set(budget % 7);
}

}  // namespace ggb
