// SPDX-License-Identifier: MIT
//
// Weapon profiles, apart from the game: which stats there are, one profile and its text file, and
// the folders the files are kept in. Nothing here touches OpenRAC, so the tests run it alone.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace profiles {

// A weapon the player can edit: the game's item id and its name.
struct Weapon {
    int item;
    const char* name;
};

inline constexpr int kWrench = 10;

inline constexpr std::array<Weapon, 25> kWeapons = {{
    {30, "Lancer"},          {42, "Gravity Bomb"},    {22, "Chopper"},
    {26, "Blitz Gun"},       {23, "Pulse Rifle"},     {27, "Minirocket Tube"},
    {24, "Seeker Gun"},      {25, "Hoverbomb Gun"},   {29, "Lava Gun"},
    {37, "Bouncer"},         {28, "Plasma Coil"},     {41, "Miniturret Glove"},
    {32, "Spiderbot Glove"}, {31, "Synthenoid"},      {45, "Shield Charger"},
    {16, "Sheepinator"},     {43, "Zodiac"},          {44, "RYNO II"},
    {9, "Clank Zapper"},     {12, "Bomb Glove"},      {14, "Visibomb Gun"},
    {17, "Decoy Glove"},     {18, "Tesla Claw"},      {53, "Walloper"},
    {kWrench, "OmniWrench"},
}};

enum class Stat {
    Damage, FireRate, ShotSpeed, Distance, MaxAmmo, Price, AmmoPrice, Xp, BlastDamage, StartAmmo, BlastRadius,
    StrikeSize, StrikeDamage  // the blast the mod adds to the wrench's hyper-strike
};
inline constexpr int kStatCount = 13;

// Percent and Own are not in the record.
enum class Width { F32, U16, S32, Percent, Own };

// How a stat is named, and where the game's weapon record keeps it.
struct StatInfo {
    const char* key;    // in a profile file
    const char* label;  // in the menu
    std::uint32_t offset;
    Width width;
};

inline constexpr std::array<StatInfo, kStatCount> kStats = {{
    {"damage", "Damage", 0x70, Width::F32},
    {"fire_rate", "Shots a second", 0x54, Width::F32},
    {"shot_speed", "Shot speed", 0x50, Width::F32},
    {"shot_distance", "Shot distance %", 0, Width::Percent},  // not in the record: mod.cpp
    {"max_ammo", "Max ammo", 0x8E, Width::U16},
    {"price", "Weapon price", 0x80, Width::S32},
    {"ammo_price", "Ammo price", 0x88, Width::U16},
    {"xp_needed", "XP to upgrade", 0x6C, Width::S32},
    {"blast_damage", "Blast damage", 0x74, Width::F32},
    {"start_ammo", "Starting ammo", 0x92, Width::U16},
    {"blast_radius", "Blast radius %", 0, Width::Percent},  // not in the record: blast.cpp
    {"strike_blast_size", "Strike blast size", 0, Width::Own},
    {"strike_blast_damage", "Strike blast damage", 0, Width::Own},
}};

inline const StatInfo& info(Stat stat) { return kStats[static_cast<std::size_t>(stat)]; }

// What the menu calls a stat of this weapon. The Walloper and the wrench have a swing, not a blast.
std::string label(int item, Stat stat);

// Limits in percent of the game's own.
struct PercentLimits {
    int least;
    int most;
};
// Of a weapon's shot distance; none for a weapon whose distance the mod cannot change.
std::optional<PercentLimits> distance_limits(int item);
// Of the blast radius of a version of a weapon (the size of the Walloper's swing, the wrench's reach); none without one.
std::optional<PercentLimits> radius_limits(int item, int version);

// Whether the weapon's second damage number is a blast's (or an arc's, or the wrench's
// hyper-strike's) of its own.
bool has_blast_damage(int item);

// One stat of one version of one weapon.
struct Key {
    int item;
    int version;  // from 1
    Stat stat;
    bool operator<(const Key& o) const {
        if (item != o.item) return item < o.item;
        if (version != o.version) return version < o.version;
        return stat < o.stat;
    }
    bool operator==(const Key& o) const {
        return item == o.item && version == o.version && stat == o.stat;
    }
};

// A profile: only what differs from the game's own balance is in it.
struct Profile {
    std::string name;
    std::map<Key, double> values;
};

// `value` made one the game can take, given the game's own (`original`).
double clamp_value(int item, Stat stat, double value, double original);

// `value` one step up (direction 1) or down (-1). Steps are about a twentieth of the original.
double step_value(int item, Stat stat, double value, double original, int direction);

// A number as the menu and the files show it.
std::string format_number(double value);

// A name the game's font and a file can hold: printable ASCII, at most kNameMost characters.
inline constexpr int kNameMost = 16;
std::string clean_name(const std::string& name);

std::string to_text(const Profile& profile);

// Reads a profile file. What it cannot read is left out, a line each in `warnings`.
Profile from_text(const std::string& text, std::vector<std::string>& warnings);

inline constexpr int kSlots = 10;

// The profiles on disk: "Profile 1.txt" to "Profile 10.txt" in the mod's folder, and a copy of
// each in a second folder (the desktop's) when there is one.
class Store {
public:
    using Log = std::function<void(const std::string&)>;

    // An empty `backup` keeps no copies.
    Store(std::filesystem::path live, std::filesystem::path backup, Log log);

    // Reads the profiles. With none in the mod's folder, the copies are brought back first. A file
    // of any other name (one a friend shared) takes the first free slot.
    void load();

    const std::optional<Profile>& at(int slot) const { return m_slots[static_cast<std::size_t>(slot)]; }
    std::optional<Profile>& at(int slot) { return m_slots[static_cast<std::size_t>(slot)]; }

    // The first free slot, -1 for none.
    int free_slot() const;

    // Writes the slot's file and its copy. Returns whether the mod's own file was written.
    bool save(int slot);

    // Empties the slot. The copy is kept, moved into the backup's "Deleted" folder. Returns
    // whether the mod's file is gone; when it is not, the slot is left as it was.
    bool remove(int slot);

private:
    void restore();
    void write_copy(int slot, const std::string& text);

    std::filesystem::path m_live;
    std::filesystem::path m_backup;
    Log m_log;
    std::array<std::optional<Profile>, kSlots> m_slots;
};

}  // namespace profiles
