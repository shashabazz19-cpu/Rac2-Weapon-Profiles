// SPDX-License-Identifier: MIT
//
// Rac2 Weapon Profiles: the part that touches the game.
//
// Going Commando keeps a record of 0xE0 bytes for every version of every weapon in a table that is
// loaded with each level. When a level has loaded, the mod keeps a copy of the game's own records
// and writes the active profile's numbers over them; changing the profile writes them again, from
// that copy. The record's layout is the SDK's (weapon_record) and rac2-decomp's
// (include/structs/weapon_row.h).
//
// Shot distance is no number in the record. Three weapons' shots carry a flight time, which the
// mod scales as each shot is fired. Blast radius is none either: blast.cpp.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#endif

#include "openrac/games/rac2.hpp"
#include "blast.h"
#include "openrac/mod.hpp"
#include "profile.h"

namespace {
namespace fs = std::filesystem;
using namespace profiles;
using openrac::gaddr;

constexpr const char* kSetting = "profile";
constexpr const char* kFolder = "Rac2 Weapon Profiles";

// The weapon table (rac2-decomp: WeaponRow).
constexpr gaddr kRecordSize = 0xE0;
constexpr int kRecords = 119;
constexpr gaddr kIsWeapon = 0x00;
constexpr gaddr kNext = 0x4A;        // s16: the next version's record, 0 at the last
constexpr gaddr kPrevious = 0x4C;    // s16: the version before's, 0 at the first
constexpr int kMostVersions = 8;

// The moby table (rac2-decomp: g_mobyTableBase), the same word on NTSC-U v1.01 and PAL.
constexpr gaddr kMobyTable = 0x001B1B5C;
constexpr gaddr kMobySize = 0x100;
constexpr gaddr kMobyVars = 0x68;
constexpr gaddr kMobyClass = 0xAA;
constexpr gaddr kRamEnd = 0x02000000;

using Table = std::vector<std::uint8_t>;

template <class T>
T field(const Table& table, int record, gaddr offset) {
    T value;
    std::memcpy(&value, table.data() + static_cast<std::size_t>(record) * kRecordSize + offset, sizeof value);
    return value;
}

struct State {
    openrac::Mod* mod = nullptr;
    std::unique_ptr<Store> store;
    int active = -1;  // the slot played with, -1 the original balance

    std::map<int, Table> originals;             // the game's own table, by level
    std::map<int, std::set<Key>> written;       // what the mod has written into a level's table
    bool pending = false;                       // a level loaded, the profile is still to be written
    bool table_bad = false;                     // the table is not where it should be: said once

    openrac::UiPage main;
    openrac::UiPage edit;
    openrac::UiPage rename;
    int weapon = 0;   // the edit page's: an index of kWeapons
    int version = 1;  // from 1
    int group = 0;    // which of kGroups' stats it lists
    std::vector<Stat> rows;  // the stats the edit page lists, from its fourth row
    int letter = 0;   // the rename page's
    bool dirty = false;
};
State s;

// ---- The table ----

const Profile* active_profile() {
    if (s.active < 0) return nullptr;
    const auto& profile = std::as_const(*s.store).at(s.active);
    return profile ? &*profile : nullptr;
}

// The table's address in the level loaded now, 0 outside a level. Item 0 is never upgraded, so its
// record is always the first.
gaddr table_address() { return s.mod->weapon_record(0); }

const Table* original_table() {
    const auto found = s.originals.find(s.mod->loaded_level());
    return found == s.originals.end() ? nullptr : &found->second;
}

// The records of `item`'s versions, first to last.
std::vector<int> versions_of(const Table& table, int item) {
    const gaddr base = table_address();
    const gaddr now = s.mod->weapon_record(item);
    if (base == 0 || now < base || (now - base) % kRecordSize != 0) return {};
    int record = static_cast<int>((now - base) / kRecordSize);
    if (record >= kRecords) return {};
    for (int n = 0; n < kMostVersions; ++n) {
        const int previous = field<std::int16_t>(table, record, kPrevious);
        if (previous <= 0 || previous >= kRecords) break;
        record = previous;
    }
    std::vector<int> out;
    while (record > 0 && record < kRecords && static_cast<int>(out.size()) < kMostVersions) {
        out.push_back(record);
        record = field<std::int16_t>(table, record, kNext);
    }
    return out;
}

// The game's own value of a stat, 0 where the weapon does not use it.
double original_value(const Table& table, int item, int version, int record, Stat stat) {
    // The game gives the Walloper's swing a damage of its own, whatever the table has.
    if (item == blast::kWalloper && stat == Stat::Damage) return blast::kWalloperDamage;
    const gaddr offset = info(stat).offset;
    switch (info(stat).width) {
        case Width::F32: {
            const double value = field<float>(table, record, offset);
            return std::isfinite(value) && value > 0 ? value : 0;
        }
        case Width::U16:
            return field<std::uint16_t>(table, record, offset);
        case Width::S32:
            return std::max(0, field<std::int32_t>(table, record, offset));
        case Width::Own:
            // The blast is off, and as strong as the hyper-strike itself.
            return stat == Stat::StrikeDamage
                       ? original_value(table, item, version, record, Stat::BlastDamage) : 0;
        case Width::Percent:
            return (stat == Stat::Distance ? distance_limits(item) : radius_limits(item, version)) ? 100 : 0;
    }
    return 0;
}

// Whether the menu offers the stat for this version, and a profile's number for it counts.
bool offers(const Table& table, const Key& key, int record) {
    if (key.stat == Stat::BlastDamage && !has_blast_damage(key.item)) return false;
    if (key.item == kWrench) {
        if (key.stat == Stat::StrikeSize) return true;
        if (key.stat != Stat::Damage && key.stat != Stat::BlastDamage && key.stat != Stat::BlastRadius
            && key.stat != Stat::StrikeDamage) return false;
    } else if (info(key.stat).width == Width::Own) {
        return false;
    }
    // A weapon may come empty and still use ammo.
    const Stat sign = key.stat == Stat::StartAmmo ? Stat::MaxAmmo : key.stat;
    return original_value(table, key.item, key.version, record, sign) > 0;
}

struct Value {
    double value;
    double original;  // what it is when the profile has no number for it
};

// The active profile's value of a stat. Without a number of its own, blast damage goes with the
// damage, the hyper-strike's added blast with the hyper-strike's damage, and starting ammo is never more than the max.
Value wanted_value(const Table& table, const Key& key, int record) {
    double original = original_value(table, key.item, key.version, record, key.stat);
    const Profile* profile = active_profile();
    if (profile == nullptr) return {original, original};
    double most = original;
    if (key.stat == Stat::BlastDamage) {
        const Value damage = wanted_value(table, {key.item, key.version, Stat::Damage}, record);
        if (damage.value != damage.original) original *= damage.value / damage.original;
    } else if (key.stat == Stat::StrikeDamage) {
        original = wanted_value(table, {key.item, key.version, Stat::BlastDamage}, record).value;
    } else if (key.stat == Stat::StartAmmo) {
        most = wanted_value(table, {key.item, key.version, Stat::MaxAmmo}, record).value;
        original = std::min(original, most);
    }
    const auto found = profile->values.find(key);
    if (found == profile->values.end() || !offers(table, key, record)) return {original, original};
    double value = clamp_value(key.item, key.stat, found->second, original);
    if (key.stat == Stat::StartAmmo) value = std::min(value, most);
    return {value, original};
}

void write_stat(const Table& table, gaddr base, int record, Stat stat, double value, double own) {
    const openrac::Memory memory = s.mod->memory();
    const gaddr offset = info(stat).offset;
    const gaddr at = base + static_cast<gaddr>(record) * kRecordSize + offset;
    // The game's own bits when nothing is changed, not a number that went through a double.
    switch (info(stat).width) {
        case Width::F32:
            memory.write(at, value == own ? field<float>(table, record, offset) : static_cast<float>(value));
            break;
        case Width::U16:
            memory.write(at, static_cast<std::uint16_t>(value));
            break;
        case Width::S32:
            memory.write(at, static_cast<std::int32_t>(value));
            break;
        case Width::Percent:
        case Width::Own:
            break;
    }
}

// Whether the active profile has a say in a stat, by its own number or through another one's.
bool has_say(const Profile& profile, const Key& key) {
    if (profile.values.count(key) != 0) return true;
    if (key.stat == Stat::BlastDamage) return profile.values.count({key.item, key.version, Stat::Damage}) != 0;
    if (key.stat == Stat::StartAmmo) return profile.values.count({key.item, key.version, Stat::MaxAmmo}) != 0;
    return false;
}

// Tells blast.cpp whether there is anything for it to do.
void arm_blasts() {
    bool blasts = false;
    bool walloper = false;
    bool reach = false;
    bool strike = false;
    if (const Profile* profile = active_profile()) {
        for (const auto& [key, value] : profile->values) {
            if (key.item == blast::kWalloper) {
                walloper = walloper || key.stat == Stat::Damage || key.stat == Stat::BlastRadius;
            } else if (key.item == kWrench) {
                reach = reach || (key.stat == Stat::BlastRadius && value != 100);
                strike = strike || (key.stat == Stat::StrikeSize && value > 0);
            } else if (key.stat == Stat::BlastRadius) {
                blasts = blasts || value != 100;
            }
        }
    }
    blast::enable({blasts, walloper, reach, strike});
}

// Writes the active profile into the level's table. A stat no profile has touched is left alone, so
// other mods' changes to it stay.
void apply() {
    arm_blasts();
    const Table* table = original_table();
    const gaddr base = table_address();
    if (table == nullptr || base == 0) return;
    std::set<Key>& written = s.written[s.mod->loaded_level()];
    const Profile* profile = active_profile();
    for (const Weapon& weapon : kWeapons) {
        const std::vector<int> records = versions_of(*table, weapon.item);
        for (std::size_t v = 0; v < records.size(); ++v) {
            for (int i = 0; i < kStatCount; ++i) {
                const Stat stat = static_cast<Stat>(i);
                const Key key{weapon.item, static_cast<int>(v) + 1, stat};
                const bool has = profile != nullptr && has_say(*profile, key);
                if (info(stat).width == Width::Percent || info(stat).width == Width::Own
                    || (!has && written.count(key) == 0)) continue;
                // The Walloper's damage is not the table's.
                if (weapon.item == blast::kWalloper && stat == Stat::Damage) continue;
                const double own = original_value(*table, key.item, key.version, records[v], stat);
                if (own <= 0 && !offers(*table, key, records[v])) continue;
                write_stat(*table, base, records[v], stat, wanted_value(*table, key, records[v]).value, own);
                if (has) {
                    written.insert(key);
                } else {
                    written.erase(key);
                }
            }
        }
    }
}

// The active profile's value of a stat, for the version of `item` the player has now.
double held_value(int item, Stat stat, double otherwise) {
    const Table* table = original_table();
    const gaddr base = table_address();
    if (active_profile() == nullptr || table == nullptr || base == 0) return otherwise;
    const int record = static_cast<int>((s.mod->weapon_record(item) - base) / kRecordSize);
    const std::vector<int> records = versions_of(*table, item);
    const auto at = std::find(records.begin(), records.end(), record);
    if (at == records.end()) return otherwise;
    const Key key{item, static_cast<int>(at - records.begin()) + 1, stat};
    return offers(*table, key, record) ? wanted_value(*table, key, record).value : otherwise;
}

// Once a level has loaded and its table can be read: keeps the game's own, then writes the profile.
void level_ready() {
    const int level = s.mod->loaded_level();
    const gaddr base = table_address();
    if (!s.pending || level < 0 || base == 0) return;
    s.pending = false;
    const openrac::Memory memory = s.mod->memory();
    const gaddr size = kRecords * kRecordSize;
    // The Lancer's record says whether this is the table: a weapon, with damage and ammo.
    const gaddr lancer = s.mod->weapon_record(30);
    if (base > kRamEnd - size || lancer <= base || lancer >= base + size
        || (lancer - base) % kRecordSize != 0 || memory.read<std::int32_t>(lancer + kIsWeapon) == 0
        || !(memory.read<float>(lancer + info(Stat::Damage).offset) > 0)
        || memory.read<std::uint16_t>(lancer + info(Stat::MaxAmmo).offset) == 0) {
        if (!s.table_bad) s.mod->error("the weapon table is not where it should be: nothing is changed");
        s.table_bad = true;
        return;
    }
    if (s.originals.count(level) == 0) {
        const std::uint8_t* from = memory.base() + base;
        s.originals[level].assign(from, from + size);
    }
    apply();
    const Profile* profile = active_profile();
    s.mod->info("level " + std::to_string(level) + ": " + (profile ? profile->name : "Original"));
}

// ---- Shot distance ----

// A shot whose flight time the mod can scale: its class, its weapon and where its time is.
struct Flight {
    int moby_class;
    int item;
    gaddr time;      // s16, in ticks
    float distance;  // how far the game lets it get from Ratchet, 0 for no limit but its time
};
constexpr Flight kFlights[] = {
    {1498, 27, 0x24, 0.0f},   // Minirocket Tube: its time is already 75 units' worth
    {3799, 44, 0x24, 60.0f},  // RYNO II: 300 ticks, but deleted 60 units from Ratchet
    {3329, 24, 0x18, 0.0f},   // Seeker Gun: 40 units' worth
};

void on_shot(void*, const openrac_weapon_shot* shot) {
    if (shot == nullptr || shot->slot < 0) return;
    const auto flight = std::find_if(std::begin(kFlights), std::end(kFlights), [&](const Flight& f) {
        return f.moby_class == shot->oclass && f.item == shot->item;
    });
    if (flight == std::end(kFlights)) return;
    const double percent = held_value(flight->item, Stat::Distance, 100);
    if (percent == 100) return;

    const openrac::Memory memory = s.mod->memory();
    const gaddr moby = memory.read<gaddr>(s.mod->relocate(kMobyTable))
                       + static_cast<gaddr>(shot->slot) * kMobySize;
    if (moby == 0 || moby > kRamEnd - kMobySize
        || memory.read<std::uint16_t>(moby + kMobyClass) != flight->moby_class) return;
    const gaddr vars = memory.read<gaddr>(moby + kMobyVars);
    if (vars == 0 || vars > kRamEnd - 0x80) return;
    const auto time = memory.read<std::int16_t>(vars + flight->time);
    if (time <= 0) return;
    double full = time;
    if (flight->distance > 0 && shot->speed > 0) {
        full = std::min(full, static_cast<double>(flight->distance / shot->speed));
    }
    const double scaled = std::clamp(std::round(full * percent / 100), 1.0, 32767.0);
    memory.write(vars + flight->time, static_cast<std::int16_t>(scaled));
}

// ---- Choosing a profile ----

int slot_of(const std::string& setting) {
    if (setting.rfind("slot_", 0) != 0) return -1;
    const int slot = std::atoi(setting.c_str() + 5) - 1;
    if (slot < 0 || slot >= kSlots) return -1;
    return std::as_const(*s.store).at(slot) ? slot : -1;
}

void save_edits() {
    if (!s.dirty) return;
    s.dirty = false;
    if (s.active >= 0) s.store->save(s.active);
}

void activate(int slot) {
    save_edits();
    s.active = slot;
    s.mod->set_setting(kSetting, slot < 0 ? std::string("original") : "slot_" + std::to_string(slot + 1));
    apply();
}

// ---- The pages of the pause menu ----

enum MainRow { ROW_PROFILE, ROW_ADD, ROW_EDIT, ROW_RENAME, ROW_DELETE };
constexpr std::uint32_t kAskDelete = 1;
constexpr const char* kLetters = " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-";

// The slots with a profile, after -1 for the original.
std::vector<int> choices() {
    std::vector<int> out{-1};
    for (int slot = 0; slot < kSlots; ++slot) {
        if (std::as_const(*s.store).at(slot)) out.push_back(slot);
    }
    return out;
}

void show_main() {
    openrac::UiContent content;
    content.title = "Weapon Profiles";
    std::vector<std::string> names;
    std::uint32_t now = 0;
    for (const int slot : choices()) {
        if (slot == s.active) now = static_cast<std::uint32_t>(names.size());
        names.push_back(slot < 0 ? "Original" : std::as_const(*s.store).at(slot)->name);
    }
    const bool own = active_profile() != nullptr;
    content.items = {
        openrac::UiItem::choice_of("Profile", names, now),
        openrac::UiItem::button("Add a copy of this profile", s.store->free_slot() >= 0),
        openrac::UiItem::button("Edit", own),
        openrac::UiItem::button("Rename", own),
        openrac::UiItem::button("Delete", own),
    };
    s.main.set(content);
}

// A row whose value Left and Right step: always the middle of three, so there is no end to reach.
openrac::UiItem stepper(const std::string& label, const std::string& value) {
    return openrac::UiItem::choice_of(label, {value, value, value}, 1);
}

// The edit page holds twelve rows, so it lists the stats in two groups.
struct Group {
    const char* name;
    std::vector<Stat> stats;
};
const std::vector<Group> kGroups = {
    {"Combat", {Stat::Damage, Stat::BlastDamage, Stat::BlastRadius, Stat::FireRate, Stat::ShotSpeed,
                Stat::Distance, Stat::StrikeSize, Stat::StrikeDamage}},
    {"Ammo and prices", {Stat::MaxAmmo, Stat::StartAmmo, Stat::Price, Stat::AmmoPrice, Stat::Xp}},
};
constexpr int kStatRow = 3;  // the first stat's row, after the weapon, the version and the group

void show_edit() {
    openrac::UiContent content;
    const Profile* profile = active_profile();
    const Table* table = original_table();
    content.title = profile ? profile->name : "Original";
    s.rows.clear();
    const Weapon& weapon = kWeapons[static_cast<std::size_t>(s.weapon)];
    std::vector<int> records;
    if (table != nullptr) records = versions_of(*table, weapon.item);
    if (profile == nullptr || records.empty()) {
        content.items = {stepper("Weapon", weapon.name),
                         openrac::UiItem::text("Not available here")};
        s.edit.set(content);
        return;
    }
    const int count = static_cast<int>(records.size());
    s.version = std::clamp(s.version, 1, count);
    content.items.push_back(stepper("Weapon", weapon.name));
    content.items.push_back(stepper("Version", "V" + std::to_string(s.version) + " of " + std::to_string(count)));
    const Group& group = kGroups[static_cast<std::size_t>(s.group)];
    content.items.push_back(stepper("Stats", group.name));
    const int record = records[static_cast<std::size_t>(s.version - 1)];
    for (const Stat stat : group.stats) {
        const Key key{weapon.item, s.version, stat};
        if (!offers(*table, key, record)) continue;
        const Value now = wanted_value(*table, key, record);
        s.rows.push_back(stat);
        content.items.push_back(stepper(label(weapon.item, stat),
                                        (stat == Stat::StrikeSize && now.value == 0 ? "Off" : format_number(now.value))
                                            + (now.value == now.original ? "" : " *")));
    }
    content.items.push_back(openrac::UiItem::button("Reset this version"));
    s.edit.set(content);
}

void show_rename() {
    const Profile* profile = active_profile();
    std::string name = profile ? profile->name : "";
    name.resize(static_cast<std::size_t>(kNameMost), ' ');
    std::vector<std::string> places;
    for (int n = 1; n <= kNameMost; ++n) places.push_back(std::to_string(n));
    openrac::UiContent content;
    content.title = profile ? profile->name : "Original";
    const char c = name[static_cast<std::size_t>(s.letter)];
    content.items = {
        openrac::UiItem::choice_of("Letter number", places, static_cast<std::uint32_t>(s.letter)),
        stepper("Letter", c == ' ' ? "(space)" : std::string(1, c)),
    };
    s.rename.set(content);
}

void on_main(const openrac::UiPage& page, const openrac::UiEvent& e) {
    if (e.is(OPENRAC_UI_SHOW)) {
        show_main();
    } else if (e.is(OPENRAC_UI_CHANGE) && e.item() == ROW_PROFILE) {
        const std::vector<int> slots = choices();
        if (e.value() >= 0 && e.value() < static_cast<int>(slots.size())) {
            activate(slots[static_cast<std::size_t>(e.value())]);
        }
        show_main();
    } else if (e.is(OPENRAC_UI_CHOOSE)) {
        if (e.item() == ROW_ADD) {
            const int slot = s.store->free_slot();
            if (slot < 0) return;
            save_edits();
            Profile copy = active_profile() ? *active_profile() : Profile{};
            copy.name = "Custom " + std::to_string(slot + 1);
            s.store->at(slot) = copy;
            if (!s.store->save(slot)) {
                s.store->at(slot).reset();
                show_main();
                return;
            }
            activate(slot);
            s.edit.open();
        } else if (e.item() == ROW_EDIT) {
            s.edit.open();
        } else if (e.item() == ROW_RENAME) {
            s.letter = 0;
            s.rename.open();
        } else if (e.item() == ROW_DELETE && active_profile() != nullptr) {
            page.confirm("Delete " + active_profile()->name + "?", kAskDelete);
        }
    } else if (e.is(OPENRAC_UI_ANSWER) && e.tag() == kAskDelete) {
        if (e.value() == 1 && s.active >= 0) {
            const int slot = s.active;
            save_edits();
            if (s.store->remove(slot)) activate(-1);
        }
        show_main();
    }
}

void on_edit(const openrac::UiPage&, const openrac::UiEvent& e) {
    if (e.is(OPENRAC_UI_SHOW)) {
        show_edit();
        return;
    }
    if (e.is(OPENRAC_UI_BACK)) {
        save_edits();
        s.main.open();
        return;
    }
    if (e.is(OPENRAC_UI_HIDE)) {
        save_edits();
        return;
    }
    const Weapon& weapon = kWeapons[static_cast<std::size_t>(s.weapon)];
    const int row = e.item() - kStatRow;
    const int rows = static_cast<int>(s.rows.size());
    if (e.is(OPENRAC_UI_CHANGE)) {
        const int direction = e.value() == 0 ? -1 : 1;
        if (e.item() == 0) {
            const int count = static_cast<int>(kWeapons.size());
            s.weapon = (s.weapon + direction + count) % count;
            s.version = 1;
        } else if (const Table* table = original_table(); table != nullptr && s.active >= 0) {
            const std::vector<int> records = versions_of(*table, weapon.item);
            const int count = static_cast<int>(records.size());
            if (count == 0 || s.version > count) return;
            if (e.item() == 1) {
                s.version = (s.version - 1 + direction + count) % count + 1;
            } else if (e.item() == 2) {
                const int groups = static_cast<int>(kGroups.size());
                s.group = (s.group + direction + groups) % groups;
            } else if (row >= 0 && row < rows && s.store->at(s.active)) {
                const Key key{weapon.item, s.version, s.rows[static_cast<std::size_t>(row)]};
                const Value now =
                    wanted_value(*table, key, records[static_cast<std::size_t>(s.version - 1)]);
                const double next = step_value(key.item, key.stat, now.value, now.original, direction);
                auto& values = s.store->at(s.active)->values;
                if (next == now.original) {
                    values.erase(key);
                } else {
                    values[key] = next;
                }
                s.dirty = true;
                apply();
            }
        }
        show_edit();
    } else if (e.is(OPENRAC_UI_CHOOSE) && row == rows && s.active >= 0 && s.store->at(s.active)) {
        for (int i = 0; i < kStatCount; ++i) {
            s.store->at(s.active)->values.erase({weapon.item, s.version, static_cast<Stat>(i)});
        }
        s.dirty = true;
        apply();
        show_edit();
    }
}

void on_rename(const openrac::UiPage&, const openrac::UiEvent& e) {
    if (e.is(OPENRAC_UI_SHOW)) {
        show_rename();
    } else if (e.is(OPENRAC_UI_BACK) || e.is(OPENRAC_UI_HIDE)) {
        if (s.active >= 0 && s.store->at(s.active)) {
            auto& name = s.store->at(s.active)->name;
            name = clean_name(name);
            if (name.empty()) name = "Custom " + std::to_string(s.active + 1);
        }
        save_edits();
        if (e.is(OPENRAC_UI_BACK)) s.main.open();
    } else if (e.is(OPENRAC_UI_CHANGE) && s.active >= 0 && s.store->at(s.active)) {
        if (e.item() == 0) {
            s.letter = std::clamp(e.value(), 0, kNameMost - 1);
        } else {
            std::string& name = s.store->at(s.active)->name;
            name.resize(static_cast<std::size_t>(kNameMost), ' ');
            char& c = name[static_cast<std::size_t>(s.letter)];
            const std::string letters = kLetters;
            const auto found = letters.find(c);
            const int count = static_cast<int>(letters.size());
            const int at = found == std::string::npos ? 0 : static_cast<int>(found);
            c = letters[static_cast<std::size_t>((at + (e.value() == 0 ? -1 : 1) + count) % count)];
            s.dirty = true;
        }
        show_rename();
    }
}

// ---- Loading ----

// The player's desktop, wherever Windows has it (OneDrive may hold it). Empty for none.
fs::path desktop() {
#ifdef _WIN32
    PWSTR found = nullptr;
    fs::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &found))) path = found;
    CoTaskMemFree(found);
    return path;
#elif defined(__ANDROID__)
    return {};
#else
    const char* home = std::getenv("HOME");
    if (home == nullptr) return {};
    const fs::path path = fs::path(home) / "Desktop";
    std::error_code error;
    return fs::is_directory(path, error) ? path : fs::path{};
#endif
}

void load(openrac::Mod& mod) {
    if (mod.game() != "rac2") throw openrac::Error("this mod is for Ratchet & Clank 2");
    if (mod.version() != "ntsc" && mod.version() != "pal") {
        throw openrac::Error("this mod is for the NTSC v1.01 and PAL discs");
    }
    if (!mod.has_weapon_shots()) throw openrac::Error("this mod needs a newer OpenRAC");
    const std::string data = mod.data_dir();
    if (data.empty()) throw openrac::Error("there is no folder to keep the profiles in");

    s.mod = &mod;
    const fs::path live = fs::u8path(data) / "profiles";
    fs::path copies = mod.setting<bool>("desktop_copy") ? desktop() : fs::path{};
    if (!copies.empty()) copies /= kFolder;
    s.store = std::make_unique<Store>(live, copies, [&mod](const std::string& text) { mod.warn(text); });
    s.store->load();
    s.active = slot_of(mod.setting<std::string>(kSetting));
    mod.info("profiles are in " + live.u8string());

    mod.hook<openrac::rac2::Level_Load>([](auto original, std::int32_t level, std::int32_t resume) {
        save_edits();
        const std::int32_t result = original(level, resume);
        s.pending = true;
        level_ready();
        return result;
    });
    // The table may only be readable a tick after the load.
    mod.on_frame([] { level_ready(); });
    mod.on_settings([] {
        const int slot = slot_of(s.mod->setting<std::string>(kSetting));
        if (slot == s.active) return;
        save_edits();
        s.active = slot;
        apply();
    });
    if (!mod.on_weapon_fire(on_shot)) mod.warn("shot distance cannot be changed here");
    blast::load(
        mod, [](int item) { return held_value(item, Stat::BlastRadius, 100); },
        [] { return held_value(blast::kWalloper, Stat::Damage, blast::kWalloperDamage); },
        [] {
            return blast::Strike{held_value(kWrench, Stat::StrikeSize, 0), held_value(kWrench, Stat::StrikeDamage, 0)};
        });

    try {
        s.main = mod.ui_page(on_main);
        s.edit = mod.ui_page(on_edit, OPENRAC_UI_OWN_BACK);
        s.rename = mod.ui_page(on_rename, OPENRAC_UI_OWN_BACK);
        mod.ui_pause_item("Weapon Profiles", s.main);
    } catch (const openrac::Error& e) {
        mod.warn(std::string("no Weapon Profiles page in the pause menu: ") + e.what());
    }
}

}  // namespace

OPENRAC_MOD_CPP("rac2-weapon-profiles", "0.3.0", load)
