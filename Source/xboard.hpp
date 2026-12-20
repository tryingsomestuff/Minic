#pragma once

#include "definition.hpp"

/*!
 * A simple, and partial, XBOARD implementation
 * Some help here : https://www.gnu.org/software/xboard/engine-intf.html
 */
namespace XBoard {
extern bool display; ///@todo use it !
void        init();
void        xboard();

void moveApplied(const bool success, const Move & m);
// the engine plays the side to move (not in force or analyze mode, and the side was not changed)
[[nodiscard]] bool engineToMove();
bool replay(size_t nbmoves);
} // namespace XBoard
