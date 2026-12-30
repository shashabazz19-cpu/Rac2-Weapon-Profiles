// SPDX-License-Identifier: MIT
//
// The size of the game's blasts, and the Walloper's swing.
//
// A blast's radius is a number in each shot's code, not in the weapon table. The mod lets the game
// do its own blast, then looks around the same point itself: with a bigger radius it hurts those
// the game's blast did not reach, with a smaller one it takes back the hits that are too far out.
#pragma once

#include "openrac/mod.hpp"

namespace blast {

// Percent of the game's own radius for the version of `item` the player has now; 100 for no change.
using RadiusOf = double (*)(int item);
// The damage of the Walloper's swing, kWalloperDamage for the game's own.
using WalloperDamage = double (*)();

inline constexpr int kWalloper = 53;
inline constexpr double kWalloperDamage = 3.0;  // a constant in the hero's code

// Only while the mod loads.
void load(openrac::Mod& mod, RadiusOf radius, WalloperDamage damage);

// Whether the active profile changes any blast, and anything of the Walloper. With neither, the
// game runs untouched.
void enable(bool blasts, bool walloper);

}  // namespace blast
