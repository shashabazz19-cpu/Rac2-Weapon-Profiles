// SPDX-License-Identifier: MIT
//
// The size of the game's blasts, the Walloper's swing, and the wrench's reach and hyper-strike blast.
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

// The blast the mod adds where the wrench's hyper-strike lands, in the game's units; size 0 for none.
struct Strike {
    double size;
    double damage;
};
using StrikeOf = Strike (*)();

inline constexpr int kWalloper = 53;
inline constexpr double kWalloperDamage = 3.0;  // a constant in the hero's code

// Only while the mod loads.
void load(openrac::Mod& mod, RadiusOf radius, WalloperDamage damage, StrikeOf strike);

// What the active profile changes. With none of it, the game runs untouched.
struct Enabled {
    bool blasts = false;
    bool walloper = false;
    bool reach = false;   // the wrench's
    bool strike = false;  // the blast of the hyper-strike
};
void enable(const Enabled& what);

}  // namespace blast
