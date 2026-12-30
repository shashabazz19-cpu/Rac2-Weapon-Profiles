// SPDX-License-Identifier: MIT
#include "blast.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "openrac/games/rac2.hpp"

namespace blast {
namespace {
using openrac::gaddr;

// The names and layouts are rac2-decomp's (structs/moby.h, collision.h, impact.h, hit_info.h).
constexpr gaddr kRamEnd = 0x02000000;
constexpr gaddr kMobyTable = 0x001B1B5C;
constexpr gaddr kMobySize = 0x100;
constexpr gaddr kPosition = 0x10;
constexpr gaddr kState = 0x20;  // u8, 0x80 and over once deleted
constexpr gaddr kFlags = 0x34;
constexpr gaddr kUpdate = 0x64;
constexpr gaddr kVars = 0x68;
constexpr gaddr kHitSlot = 0xA8;  // u8: the moby's waiting hit in the queue
constexpr gaddr kClass = 0xAA;
constexpr gaddr kCommand = 0xBC;
constexpr std::uint8_t kDeleted = 0xFD;
constexpr std::uint8_t kNoHit = 0xFF;
constexpr std::uint32_t kTakesHits = 0x4000;

constexpr gaddr kCollision = 0x001BAF80;  // g_collision_hit: what the last query found
constexpr gaddr kNextHit = 0x14;          // the queue's next place
constexpr gaddr kFound = 0x18;            // the part a query writes and the game may still read
constexpr gaddr kFoundSize = 0x18;
constexpr gaddr kNearby = 0x001BF000;  // the mobys a ball query found
constexpr int kNearbyMost = 128;
constexpr gaddr kQueue = 0x001BF200;  // g_impact_queue
constexpr gaddr kQueueEntry = 0x40;
constexpr std::uint32_t kQueueSize = 64;

constexpr gaddr kRecordLevel = 0x04;
constexpr gaddr kRecordDamage = 0x70;
constexpr gaddr kRecordBlast = 0x74;

constexpr gaddr kHeroRot = 0x90;
constexpr gaddr kHeroPosition = 0x80;
constexpr gaddr kHeroStateTimer = 0x1B8;
constexpr gaddr kHeroHandMoby = 0x1220;
constexpr gaddr kHeroMoby = 0x2290;
constexpr gaddr kHeroState = 0x2294;
constexpr std::int32_t kSwinging = 0x1F;
constexpr std::uint16_t kWalloperClass = 0xB4;

// The wrench (wrench_update.c, structs/hero.h, structs/hero_attack.h).
constexpr int kWrench = 10;
constexpr std::uint16_t kWrenchClass = 0x47;
constexpr gaddr kHeroHandle = 0xB60;  // the swing's segment now, then the tick before's
constexpr gaddr kHeroTip = 0xB70;
constexpr gaddr kHeroLastHandle = 0xB80;
constexpr gaddr kHeroLastTip = 0xB90;
constexpr gaddr kHeroAttack = 0xBFC;  // s16: the row of the attack table
constexpr gaddr kHeroThrowFlip = 0xC0C;
constexpr gaddr kHeroAnimChanging = 0xC2C;
constexpr gaddr kHeroAnimFrame = 0xC38;
constexpr gaddr kHeroMode = 0x229C;
constexpr std::int32_t kSlamState = 0x14;
constexpr std::int32_t kGrindAttackState = 0x2A;
constexpr std::int32_t kMagnetAttackState = 0x6D;
constexpr std::int32_t kAttackMode = 6;
constexpr std::int32_t kGrindMode = 0xF;
constexpr float kSlamLands = 25.7f;  // the frame of the hyper-strike's rumble and the Box Breaker
constexpr gaddr kAttacks = 0x0025D990;  // in level 0's program, on both discs
constexpr gaddr kAttackSize = 0x2C;
constexpr gaddr kAttackFirst = 0x1C;  // the frames it hits from and to
constexpr gaddr kAttackLast = 0x20;
constexpr std::uint8_t kThrown = 10;  // the wrench's own states: flying out, coming back
constexpr std::uint8_t kReturning = 11;
constexpr std::uint32_t kHasTargetInfo = 0x20;

// The Minirocket Tube's rocket: its explosion shows where the hyper-strike lands.
constexpr int kRocketClass = 1498;
constexpr int kRocketItem = 27;

// The game's queries: the mobys a ball touches, and the first thing on a line.
using BallFn = int (*)(gaddr position, int flags, gaddr skip, gaddr record, float radius);
using LineFn = int (*)(int from, int to, int flags, int skip, int record);

using Vec = std::array<float, 3>;
using Mobys = std::vector<gaddr>;

// What a blast's hit carries.
struct Hit {
    std::uint32_t flags;
    std::uint8_t kind;
    std::uint8_t strength;
    float damage;
    std::uint16_t source_class;
    bool class_of_target;  // the Gravity Bomb's: the hit names its target's class
};

// One of the game's blasts: a ball, and who it passes over.
struct Ball {
    Vec centre;
    float radius;
    int flags;
    gaddr skip;
};

// A shot as it was before its update.
struct Before {
    int slot = -1;
    gaddr moby = 0;
    std::uint16_t oclass = 0;
    std::uint8_t state = 0;
    std::uint8_t command = 0;
    Vec position{};
    std::uint32_t next_hit = 0;
    std::array<std::uint8_t, 0x50> vars{};
};

// A hit that was waiting before the explosion shown for the hyper-strike went off.
struct Waiting {
    gaddr target = 0;
    std::uint32_t flags = 0;
};

// That explosion: a rocket whose own hits are taken back.
struct Show {
    gaddr moby = 0;
    int ticks = 0;  // since it was made
    std::uint32_t next_hit = 0;
    std::array<Waiting, kQueueSize> waiting{};
};

struct State {
    openrac::Mod* mod = nullptr;
    bool pal = false;
    gaddr hero = 0;
    RadiusOf radius = nullptr;
    WalloperDamage walloper_damage = nullptr;
    BallFn ball = nullptr;
    LineFn line = nullptr;
    StrikeOf strike = nullptr;
    bool gate = false;  // whether the mod is told of each moby's update
    Enabled on;
    Before before;
    Show show;
    bool slam_armed = false;
};
State b;

openrac::Memory memory() { return b.mod->memory(); }
gaddr collision() { return b.mod->relocate(kCollision); }
gaddr queue(std::uint32_t index) { return b.mod->relocate(kQueue) + (index % kQueueSize) * kQueueEntry; }
std::uint32_t next_hit() { return memory().read<std::uint32_t>(collision() + kNextHit) % kQueueSize; }
bool is_moby(gaddr moby) { return moby != 0 && moby <= kRamEnd - kMobySize && moby % 16 == 0; }

Vec read_vec(gaddr at) {
    return {memory().read<float>(at), memory().read<float>(at + 4), memory().read<float>(at + 8)};
}
void write_vec(gaddr at, const Vec& v, float w) {
    for (gaddr i = 0; i < 3; ++i) memory().write(at + i * 4, v[i]);
    memory().write(at + 12, w);
}
template <class T>
T old_var(gaddr offset) {
    T value;
    std::memcpy(&value, b.before.vars.data() + offset, sizeof value);
    return value;
}

// Puts back what the mod's own queries write over, so the game never sees them.
class KeepFound {
public:
    KeepFound() { std::memcpy(m_kept.data(), memory().base() + collision() + kFound, m_kept.size()); }
    ~KeepFound() { std::memcpy(memory().base() + collision() + kFound, m_kept.data(), m_kept.size()); }
    KeepFound(const KeepFound&) = delete;
    KeepFound& operator=(const KeepFound&) = delete;

private:
    std::array<std::uint8_t, kFoundSize> m_kept{};
};

// The mobys the ball touches at `scale` times its size. Only looks: nothing is hurt.
Mobys touched(const Ball& ball, float scale) {
    const openrac::StackFrame room(*b.mod, 16);
    write_vec(room.address(), ball.centre, 1.0f);
    const int count =
        std::clamp(b.ball(room.address(), ball.flags, ball.skip, 0, ball.radius * scale), 0, kNearbyMost);
    Mobys out;
    const gaddr list = b.mod->relocate(kNearby);
    for (int i = 0; i < count; ++i) {
        const gaddr moby = memory().read<gaddr>(list + static_cast<gaddr>(i) * 4);
        if (is_moby(moby)) out.push_back(moby);
    }
    return out;
}

bool holds(const Mobys& mobys, gaddr moby) {
    return std::find(mobys.begin(), mobys.end(), moby) != mobys.end();
}

void post(gaddr target, gaddr source, const Vec& push, const Hit& hit) {
    const auto send = b.mod->hook_entry<openrac::rac2::Moby_PostHit>();
    if (send == nullptr) return;
    const openrac::StackFrame room(*b.mod, 0x30);
    const gaddr at = room.address();
    write_vec(at, push, 5627.925f);  // the game's mark for a push the sender chose
    memory().write(at + 0x10, source);
    memory().write(at + 0x14, hit.flags);
    memory().write(at + 0x18, hit.kind);
    memory().write(at + 0x19, hit.strength);
    memory().write(at + 0x1A, hit.class_of_target ? memory().read<std::uint16_t>(target + kClass)
                                                 : hit.source_class);
    memory().write(at + 0x1C, hit.damage);
    memory().write(at + 0x20, std::int32_t{1});
    memory().write(at + 0x24, hit.damage);
    memory().write(at + 0x28, std::int32_t{0});
    memory().write(at + 0x2C, std::int32_t{0});
    send(target, at);
}

// Hurts those in `outer` whom the game's own blast (`inner`) did not reach. Never Ratchet.
void grow(const Mobys& inner, const Mobys& outer, gaddr source, const Vec& from, const Hit& hit,
          const Vec* push) {
    const gaddr hero = memory().read<gaddr>(b.hero + kHeroMoby);
    for (const gaddr target : outer) {
        if (target == hero || target == source || holds(inner, target)
            || memory().read<std::uint8_t>(target + kState) >= 0x80
            || (memory().read<std::uint32_t>(target + kFlags) & kTakesHits) == 0
            // The Mini-Nuke's own bomb, which the Gravity Bomb's blasts pass over.
            || (hit.class_of_target && memory().read<std::uint16_t>(target + kClass) == 0xA5A)) {
            continue;
        }
        const Vec at = read_vec(target + kPosition);
        Vec away{at[0] - from[0], at[1] - from[1], at[2] - from[2]};
        const float length = std::sqrt(away[0] * away[0] + away[1] * away[1] + away[2] * away[2]);
        for (float& part : away) part = length > 0.001f ? part / length : 0.0f;
        post(target, source, push != nullptr ? *push : away, hit);
    }
}

// Takes back the hit at `index` of the queue, if its target still waits for it.
void take_back(std::uint32_t index) {
    const gaddr target = memory().read<gaddr>(queue(index) + 0x38);
    if (is_moby(target) && memory().read<std::uint8_t>(target + kHitSlot) == index % kQueueSize) {
        memory().write(target + kHitSlot, kNoHit);
    }
}

// The hits `source` queued since the queue's place was `first`.
std::vector<std::uint32_t> hits_of(gaddr source, std::uint32_t first) {
    std::vector<std::uint32_t> out;
    const std::uint32_t end = next_hit();
    for (std::uint32_t i = first % kQueueSize; i != end; i = (i + 1) % kQueueSize) {
        if (memory().read<gaddr>(queue(i) + 0x20) == source) out.push_back(i);
    }
    return out;
}

// Makes the blast the shot has just done `scale` times its size.
void resize(const Ball& ball, float scale, gaddr source, const Hit& hit) {
    const KeepFound keep;
    const Mobys outer = touched(ball, scale);
    if (scale > 1) {
        grow(touched(ball, 1), outer, source, ball.centre, hit, nullptr);
        return;
    }
    // What the shot itself struck is at the centre, so it is always in the smaller ball.
    for (const std::uint32_t i : hits_of(source, b.before.next_hit)) {
        if (!holds(outer, memory().read<gaddr>(queue(i) + 0x38))) take_back(i);
    }
}

float record_float(int item, gaddr offset) {
    const gaddr record = b.mod->weapon_record(item);
    return record == 0 ? 0.0f : memory().read<float>(record + offset);
}
bool upgraded(int item) {
    const gaddr record = b.mod->weapon_record(item);
    return record != 0 && memory().read<std::uint8_t>(record + kRecordLevel) != 0;
}
// The scale of an item's blast, 1 for the game's own.
float scale_of(int item) { return static_cast<float>(b.radius(item) / 100.0); }

// The Lava Gun does its splashes inside the gun's own update: each blob that lands on an enemy
// hits it, then splashes around it. The queue tells which hits were which.
void lava_gun(gaddr gun, float scale) {
    const float direct = record_float(29, kRecordDamage);
    const float splash = record_float(29, kRecordBlast);
    const Vec from = read_vec(gun + kPosition);
    const std::vector<std::uint32_t> hits = hits_of(gun, b.before.next_hit);
    if (hits.empty()) return;
    const KeepFound keep;
    // Those at the nozzle are hit by the stream, which does not splash.
    const gaddr vars = memory().read<gaddr>(gun + kVars);
    Mobys at_nozzle;
    if (vars != 0 && vars <= kRamEnd - 0x10) at_nozzle = touched({read_vec(vars), 0.5f, 0x10, gun}, 1);
    const Hit hit{0x910000, 9, 1, splash, 0, true};
    for (std::size_t n = 0; n < hits.size(); ++n) {
        const gaddr target = memory().read<gaddr>(queue(hits[n]) + 0x38);
        if (memory().read<float>(queue(hits[n]) + 0x2C) != direct || !is_moby(target)
            || holds(at_nozzle, target)) {
            continue;
        }
        const Ball ball{read_vec(target + kPosition), 1.5f, 0x10, gun};
        const Mobys inner = touched(ball, 1);
        const Mobys outer = touched(ball, scale);
        // The splash's own hits follow the blob's.
        while (n + 1 < hits.size() && memory().read<float>(queue(hits[n + 1]) + 0x2C) == splash
               && holds(inner, memory().read<gaddr>(queue(hits[n + 1]) + 0x38))) {
            ++n;
            const gaddr by = memory().read<gaddr>(queue(hits[n]) + 0x38);
            if (scale < 1 && by != target && !holds(outer, by)) take_back(hits[n]);
        }
        if (scale > 1) grow(inner, outer, gun, from, hit, nullptr);
    }
}

// The weapon whose blast a class of moby does, 0 for any other class.
int weapon_of(std::uint16_t oclass) {
    switch (oclass) {
        case 0x79: return 12;    // the Bomb Glove's bomb
        case 0x5DA: return 27;   // the Minirocket Tube's rocket (1498)
        case 0xED7: return 44;   // the RYNO II's rocket (3799)
        case 0xD01: return 24;   // the Seeker Gun's shot (3329)
        case 0x5D8: return 25;   // the hoverbomb (1496)
        case 0xCE5:              // the Gravity Bomb's blast
        case 0xC06: return 42;   // the Mini-Nuke's
        case 0xAC: return 14;    // the visibomb
        case 0xCF7: return 23;   // the upgraded Pulse Rifle's bolt
        case 0x5C9: return 29;   // the Lava Gun itself
        default: return 0;
    }
}

// Right after a shot's update: finds out whether it did its blast in it, and how big.
void after(gaddr moby) {
    const Before& was = b.before;
    const int item = weapon_of(was.oclass);
    const float scale = scale_of(item);
    if (scale == 1) return;
    const auto state = memory().read<std::uint8_t>(moby + kState);
    const auto command = memory().read<std::uint8_t>(moby + kCommand);
    const bool gone = state >= 0x80;
    const Vec here = read_vec(moby + kPosition);
    const gaddr hero = memory().read<gaddr>(b.hero + kHeroMoby);
    const float blast_damage = record_float(item, kRecordBlast);
    switch (was.oclass) {
        case 0x79: {
            const bool big = upgraded(12);
            float radius = 0;
            if (was.state == 0 && state == 1) {
                radius = big ? 1.0f : 0.5f;  // it lands
            } else if (was.state == 1) {
                // It grows over a quarter of a second: 15 ticks, 12 on PAL.
                const float full = big ? 5.5f : 2.5f;
                radius = 0.5f + (full - 0.5f) * static_cast<float>(was.command) / (b.pal ? 12.0f : 15.0f);
            } else {
                return;
            }
            resize({here, radius, 0x10, moby}, scale, moby,
                   {0x830000, 2, 1, record_float(12, kRecordDamage), was.oclass, false});
            return;
        }
        case 0x5DA:
        case 0xED7:
            // Deleted without a command, it only ran out of time. The RYNO II's rockets go by the
            // Minirocket Tube's version too.
            if (!gone || was.state >= 0x80 || command == 0) return;
            resize({here, upgraded(27) ? 3.0f : 4.0f, 0x10, moby}, scale, moby,
                   {0x810000, 3, 1, blast_damage, was.oclass, false});
            return;
        case 0xD01: {
            if (!gone || was.state >= 0x80) return;
            for (const float part : here) {
                if (part < 2 || part > 1021) return;  // it left the level
            }
            resize({here, 2.0f, 1, 0}, scale, moby, {0x810000, 3, 2, blast_damage, was.oclass, false});
            return;
        }
        case 0x5D8:
            if (!gone || was.state >= 0x80) return;
            for (const float part : here) {
                if (part < 2 || part > 1021) return;
            }
            resize({here, 6.0f, 1, hero}, scale, moby,
                   {0x810000, 3, 2, old_var<float>(0x18), was.oclass, false});
            return;
        case 0xCE5:
        case 0xC06: {
            if (was.state > 1 || gone) return;
            const int ticks = b.pal ? 17 : 20;
            const int left = was.state == 0 ? ticks : std::clamp(old_var<std::int32_t>(0x14), 0, ticks);
            const float full = was.oclass == 0xC06 ? 8.0f : 6.0f;
            const float radius = (1.0f - static_cast<float>(left) / static_cast<float>(ticks)) * full;
            resize({here, radius + 0.001f, 0, moby}, scale, moby,
                   {0x830000, 5, 3, blast_damage, 0, true});
            return;
        }
        case 0xAC: {
            // Its time goes below 0 in the tick it blows up.
            const gaddr vars = memory().read<gaddr>(moby + kVars);
            if (vars == 0 || vars > kRamEnd - 0x50 || gone) return;
            if (old_var<std::int32_t>(0x10) <= 0 || memory().read<std::int32_t>(vars + 0x10) >= 0) return;
            // One that strikes Ratchet himself does no blast.
            const Vec ratchet = read_vec(b.hero + kHeroPosition);
            if (std::hypot(here[0] - ratchet[0], here[1] - ratchet[1]) < 1.0f
                && std::fabs(here[2] - ratchet[2]) < 2.0f) return;
            resize({here, 4.0f, 0x10, moby}, scale, moby,
                   {0x830000, 3, 2, record_float(14, kRecordDamage), was.oclass, false});
            return;
        }
        case 0xCF7: {
            // It ends at a hit or when its time is up; the line it flew tells which, and where.
            if (was.state > 1 || state != 2 || !upgraded(23)) return;
            const bool apart = old_var<std::int32_t>(0x28) == 1;
            const gaddr vars = memory().read<gaddr>(moby + kVars);
            if (apart && (vars == 0 || vars > kRamEnd - 0x50)) return;
            Vec start = was.position;
            if (apart) std::memcpy(start.data(), was.vars.data() + 0x40, sizeof start);
            const KeepFound keep;
            {
                const openrac::StackFrame room(*b.mod, 0x20);
                write_vec(room.address(), start, 1.0f);
                write_vec(room.address() + 0x10, apart ? read_vec(vars + 0x40) : here, 1.0f);
                if (b.line(static_cast<int>(room.address()), static_cast<int>(room.address() + 0x10), 0,
                           static_cast<int>(hero), 0) == 0) return;
            }
            resize({read_vec(collision() + 0x20), 2.0f, 1, hero}, scale, moby,
                   {0x810000, 3, 2, blast_damage, was.oclass, false});
            return;
        }
        case 0x5C9:
            if (!gone && !upgraded(29)) lava_gun(moby, scale);
            return;
        default:
            return;
    }
}

// ---- The wrench ----

float length_of(const Vec& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
Vec between(const Vec& from, const Vec& to, float part) {
    return {from[0] + (to[0] - from[0]) * part, from[1] + (to[1] - from[1]) * part,
            from[2] + (to[2] - from[2]) * part};
}

void add(Mobys& to, const Mobys& more) {
    for (const gaddr moby : more) {
        if (!holds(to, moby)) to.push_back(moby);
    }
}

// Whether the swing hits in this tick, by the game's own test.
bool swing_hits(std::int32_t state, std::int32_t mode, const Vec& stand, const Vec& tip) {
    if (mode != kAttackMode && state != kGrindAttackState) return false;
    if (memory().read<std::int32_t>(b.hero + kHeroAnimChanging) != 0) return false;
    const int row = memory().read<std::int16_t>(b.hero + kHeroAttack);
    if (row < 0 || row >= 64) return false;
    const gaddr attack = b.mod->relocate_level(0, kAttacks) + static_cast<gaddr>(row) * kAttackSize;
    const auto first = memory().read<std::int32_t>(attack + kAttackFirst);
    const auto last = memory().read<std::int32_t>(attack + kAttackLast);
    const float frame = memory().read<float>(b.hero + kHeroAnimFrame);
    if (first < 0 || last > 300 || !(frame >= static_cast<float>(first) && frame <= static_cast<float>(last))) {
        return false;
    }
    if (mode == kGrindMode || state == kMagnetAttackState || state == kSlamState) return true;
    // Never behind him.
    const float yaw = memory().read<float>(b.hero + kHeroRot + 8);
    return std::cos(yaw) * (tip[0] - stand[0]) + std::sin(yaw) * (tip[1] - stand[1]) >= 0;
}

// Adds those a longer wrench reaches, or takes back the hits a shorter one does not.
void reach(gaddr wrench, const Mobys& outer, float scale, float damage, const Vec& from, const Hit& hit,
           const Vec& push) {
    Mobys inner{wrench};
    for (const std::uint32_t i : hits_of(wrench, b.before.next_hit)) {
        const gaddr target = memory().read<gaddr>(queue(i) + 0x38);
        if (scale > 1) {
            inner.push_back(target);
        } else if (memory().read<float>(queue(i) + 0x2C) == damage && !holds(outer, target)) {
            take_back(i);
        }
    }
    if (scale > 1) grow(inner, outer, wrench, from, hit, &push);
}

// Right after the wrench's update, in which it did its hits.
void wrench_after(gaddr wrench) {
    const float scale = scale_of(kWrench);
    if (scale == 1 || memory().read<gaddr>(b.hero + kHeroHandMoby) != wrench) return;
    const Vec stand = read_vec(b.hero + kHeroPosition);
    const std::uint8_t state = b.before.state;
    if (state == kThrown || state == kReturning) {
        // The game's own shape: a ball of 0.4 at each end of it.
        const KeepFound keep;
        const Vec here = read_vec(wrench + kPosition);
        const float damage = record_float(kWrench, kRecordDamage);
        const Mobys outer = touched({here, 0.9f, 0, memory().read<gaddr>(b.hero + kHeroMoby)}, scale);
        Vec push{here[0] - b.before.position[0], here[1] - b.before.position[1], 0};
        const float length = length_of(push);
        const float strength = state == kThrown ? 1.2f : 0.37f;
        for (float& part : push) part = length > 0.001f ? part / length * strength : 0.0f;
        push[2] = 1;
        const auto flip = memory().read<std::int32_t>(b.hero + kHeroThrowFlip);
        reach(wrench, outer, scale, damage, here,
              {0x10000, 0, 1, damage, static_cast<std::uint16_t>(flip + 1), false}, push);
        return;
    }
    if (state != 0) return;
    const auto doing = memory().read<std::int32_t>(b.hero + kHeroState);
    const auto mode = memory().read<std::int32_t>(b.hero + kHeroMode);
    const Vec handle = read_vec(b.hero + kHeroHandle);
    const Vec tip = read_vec(b.hero + kHeroTip);
    if (!swing_hits(doing, mode, stand, tip)) return;
    const Vec last_handle = read_vec(b.hero + kHeroLastHandle);
    const Vec last_tip = read_vec(b.hero + kHeroLastTip);
    const bool slam = doing == kSlamState;
    const float damage = record_float(kWrench, slam ? kRecordBlast : kRecordDamage);
    // The end of the wrench; a longer one is thicker too, a shorter one still gets to low enemies.
    const float ball = (mode == kGrindMode ? 0.7f : slam ? 0.47f : 0.35f) * std::max(scale, 1.0f);
    // What the swing passed in the tick, unless the points of the tick before are another swing's.
    const float moved = length_of({tip[0] - last_tip[0], tip[1] - last_tip[1], tip[2] - last_tip[2]});
    const int turns = moved < 3 ? 3 : 1;
    const float full = length_of({tip[0] - handle[0], tip[1] - handle[1], tip[2] - handle[2]}) * scale;
    const int balls = std::clamp(static_cast<int>(std::ceil(full / ball)), 1, 6);
    const KeepFound keep;
    const gaddr hero = memory().read<gaddr>(b.hero + kHeroMoby);
    Mobys outer;
    for (int turn = 1; turn <= turns; ++turn) {
        const float part = static_cast<float>(turn) / static_cast<float>(turns);
        const Vec from = between(last_handle, handle, part);
        const Vec to = between(last_tip, tip, part);
        for (int n = 1; n <= balls; ++n) {
            const Vec at = between(from, to, scale * static_cast<float>(n) / static_cast<float>(balls));
            add(outer, touched({at, ball, 0, hero}, 1));
        }
    }
    const float yaw = memory().read<float>(b.hero + kHeroRot + 8);
    const float strength = slam ? 1.55f : 1.0f;
    reach(wrench, outer, scale, damage, stand, {0x10000, 0, 1, damage, kWrenchClass, false},
          {std::cos(yaw) * strength, std::sin(yaw) * strength, 1});
}

// Whether the last to hurt `target` was `source`: the game makes a second hit by the same one
// within ten ticks do nothing.
bool just_hit_by(gaddr target, gaddr source) {
    if ((memory().read<std::uint32_t>(target + kFlags) & kHasTargetInfo) == 0) return false;
    const gaddr vars = memory().read<gaddr>(target + kVars);
    if (vars == 0 || vars > kRamEnd - 0x20) return false;
    const gaddr info = memory().read<gaddr>(vars);
    if (info == 0 || info > kRamEnd - 0x30 || info % 4 != 0) return false;
    return memory().read<gaddr>(info + 0x18) == source && memory().read<std::int16_t>(info + 0x1C) != 0;
}

// The blast of a hyper-strike that lands in this tick.
void strike(gaddr hero) {
    const Strike wanted = b.strike();
    if (!(wanted.size > 0)) return;
    const gaddr wrench = memory().read<gaddr>(b.hero + kHeroHandMoby);
    const Vec stand = read_vec(b.hero + kHeroPosition);
    Vec centre = read_vec(b.hero + kHeroTip);
    const float apart = length_of({centre[0] - stand[0], centre[1] - stand[1], centre[2] - stand[2]});
    if (!(apart < 5)) centre = stand;
    const float damage = static_cast<float>(wanted.damage);
    if (b.ball != nullptr && damage > 0) {
        const KeepFound keep;
        Mobys by_hero;
        Mobys by_wrench;
        for (const gaddr moby : touched({centre, static_cast<float>(wanted.size), 0x10, hero}, 1)) {
            if (moby == wrench) continue;
            (is_moby(wrench) && just_hit_by(moby, hero) ? by_wrench : by_hero).push_back(moby);
        }
        const Hit hit{0x830000, 2, 1, damage, kWrenchClass, false};
        grow({}, by_hero, hero, centre, hit, nullptr);
        grow({}, by_wrench, wrench, centre, hit, nullptr);
    }
    // Only for show, so only where its own hits can be taken back.
    if (!b.gate) return;
    // From just above the ground into it; a rocket flies as far in a tick as its velocity is long.
    const float yaw = memory().read<float>(b.hero + kHeroRot + 8);
    const float from[3] = {centre[0], centre[1], centre[2] + 0.6f};
    const float velocity[3] = {0.2f * std::cos(yaw), 0.2f * std::sin(yaw), -1.2f};
    const int slot = b.mod->moby_spawn_live(kRocketClass, from, velocity, -1, -1, kRocketItem,
                                            OPENRAC_SPAWN_LIVE_DETONATE);
    const gaddr table = memory().read<gaddr>(b.mod->relocate(kMobyTable));
    b.show.ticks = 0;
    if (slot < 0 || table == 0) return;
    const gaddr rocket = table + static_cast<gaddr>(slot) * kMobySize;
    if (memory().read<gaddr>(rocket + kUpdate) == 0) {
        // This level has no such rocket: the moby would stay forever, unseen.
        memory().write(rocket + kState, kDeleted);
        return;
    }
    b.show.moby = rocket;
}

void slam(gaddr hero) {
    // It goes off in its first update; one that never had it went with its level.
    if (b.show.moby != 0 && ++b.show.ticks > 3) b.show.moby = 0;
    if (memory().read<std::int32_t>(b.hero + kHeroState) != kSlamState) {
        b.slam_armed = false;
        return;
    }
    if (memory().read<std::int32_t>(b.hero + kHeroAnimChanging) != 0) return;
    if (!(memory().read<float>(b.hero + kHeroAnimFrame) > kSlamLands)) {
        b.slam_armed = true;
    } else if (b.slam_armed) {
        b.slam_armed = false;
        strike(hero);
    }
}

void show_before() {
    b.show.next_hit = next_hit();
    for (std::uint32_t i = 0; i < kQueueSize; ++i) {
        const gaddr target = memory().read<gaddr>(queue(i) + 0x38);
        const bool waits = is_moby(target) && memory().read<std::uint8_t>(target + kHitSlot) == i;
        b.show.waiting[i] = {waits ? target : 0, memory().read<std::uint32_t>(queue(i) + 0x24)};
    }
}

// The rocket has gone off: its hits are taken back, and those they replaced wait again.
void show_after() {
    const std::vector<std::uint32_t> hits = hits_of(b.show.moby, b.show.next_hit);
    for (const std::uint32_t i : hits) take_back(i);
    for (std::uint32_t i = 0; i < kQueueSize; ++i) {
        const gaddr target = b.show.waiting[i].target;
        if (target == 0 || std::find(hits.begin(), hits.end(), i) != hits.end()
            || memory().read<gaddr>(queue(i) + 0x38) != target) continue;
        const auto now = memory().read<std::uint8_t>(target + kHitSlot);
        if (now != kNoHit && now != i) continue;
        memory().write(target + kHitSlot, static_cast<std::uint8_t>(i));
        memory().write(queue(i) + 0x24, b.show.waiting[i].flags);
    }
    b.show.moby = 0;
}

int on_moby(void*, int slot, int phase) {
    if (!(b.on.blasts || b.on.reach || b.show.moby != 0) || slot < 0) return 0;
    if (phase == OPENRAC_MOBY_BEFORE) {
        b.before.slot = -1;
        const gaddr table = memory().read<gaddr>(b.mod->relocate(kMobyTable));
        const gaddr moby = table + static_cast<gaddr>(slot) * kMobySize;
        if (table == 0 || !is_moby(moby)) return 0;
        const auto oclass = memory().read<std::uint16_t>(moby + kClass);
        const bool shown = moby == b.show.moby;
        if (shown && oclass != kRocketClass) b.show.moby = 0;
        if (!shown && !(b.on.blasts && weapon_of(oclass) != 0) && !(b.on.reach && oclass == kWrenchClass)) {
            return 0;
        }
        if (b.show.moby == moby) show_before();
        Before& was = b.before;
        was.slot = slot;
        was.moby = moby;
        was.oclass = oclass;
        was.state = memory().read<std::uint8_t>(moby + kState);
        was.command = memory().read<std::uint8_t>(moby + kCommand);
        was.position = read_vec(moby + kPosition);
        was.next_hit = next_hit();
        const gaddr vars = memory().read<gaddr>(moby + kVars);
        was.vars.fill(0);
        if (vars != 0 && vars <= kRamEnd - was.vars.size()) {
            std::memcpy(was.vars.data(), memory().base() + vars, was.vars.size());
        }
    } else if (phase == OPENRAC_MOBY_AFTER && slot == b.before.slot) {
        b.before.slot = -1;
        if (b.before.moby == b.show.moby) {
            show_after();
        } else if (memory().read<std::uint16_t>(b.before.moby + kClass) != b.before.oclass) {
            return 0;
        } else if (b.before.oclass == kWrenchClass) {
            if (b.ball != nullptr) wrench_after(b.before.moby);
        } else {
            after(b.before.moby);
        }
    }
    return 0;
}

// The Walloper: no shot, but three balls in front of Ratchet for part of the swing.
template <class Original>
void hero_update(Original original) {
    if (!b.on.walloper && !b.on.strike) {
        original();
        return;
    }
    const std::int32_t tick = memory().read<std::int32_t>(b.hero + kHeroStateTimer);
    const bool swinging = memory().read<std::int32_t>(b.hero + kHeroState) == kSwinging;
    const Vec stand = read_vec(b.hero + kHeroPosition);
    const std::uint32_t first = next_hit();
    original();
    const gaddr hero = memory().read<gaddr>(b.hero + kHeroMoby);
    if (b.on.strike && is_moby(hero)) slam(hero);
    if (!b.on.walloper) return;
    const gaddr hand = memory().read<gaddr>(b.hero + kHeroHandMoby);
    // A state that began in this very update is in its first tick, before any hit.
    if (!swinging || !is_moby(hero) || !is_moby(hand)
        || memory().read<std::uint16_t>(hand + kClass) != kWalloperClass) return;

    const float damage = static_cast<float>(b.walloper_damage());
    std::vector<std::uint32_t> hits;
    for (const std::uint32_t i : hits_of(hero, first)) {
        if (memory().read<std::uint16_t>(queue(i) + 0x2A) == kWalloperClass) hits.push_back(i);
    }
    for (const std::uint32_t i : hits) {
        if (memory().read<float>(queue(i) + 0x2C) != static_cast<float>(kWalloperDamage)) continue;
        memory().write(queue(i) + 0x2C, damage);
    }

    const float scale = scale_of(kWalloper);
    // Ticks 11 to 21 of the swing, 9 to 17 on PAL.
    if (scale == 1 || b.ball == nullptr || tick < (b.pal ? 9 : 11) || tick > (b.pal ? 17 : 21)) return;
    const KeepFound keep;
    const float yaw = memory().read<float>(b.hero + kHeroRot + 8);
    Mobys inner;
    Mobys outer;
    for (const float turn : {0.0f, -0.87266463f, 0.87266463f}) {
        // A smaller swing stays as close to the ground, or it would pass over low enemies.
        const auto ball = [&](float size) {
            const float reach = 0.8f * size;
            return Ball{{stand[0] + std::cos(yaw + turn) * reach, stand[1] + std::sin(yaw + turn) * reach,
                         stand[2] + 0.55f * std::min(size, 1.0f)}, reach, 0, hero};
        };
        for (const gaddr moby : touched(ball(1), 1)) inner.push_back(moby);
        for (const gaddr moby : touched(ball(scale), 1)) {
            if (!holds(outer, moby)) outer.push_back(moby);
        }
    }
    if (scale > 1) {
        const Vec push{2 * std::cos(yaw), 2 * std::sin(yaw), 1.3f};
        // Not the Walloper in his hand either.
        inner.push_back(hand);
        grow(inner, outer, hero, stand, {0x30000, 0, 3, damage, kWalloperClass, false}, &push);
        return;
    }
    for (const std::uint32_t i : hits) {
        if (!holds(outer, memory().read<gaddr>(queue(i) + 0x38))) take_back(i);
    }
}

// A function of the game's executable: by its name in OpenRAC, else by its address.
template <class Fn>
Fn find(gaddr address) {
    char name[16];
    std::snprintf(name, sizeof name, "func_%08X", static_cast<unsigned>(address));
    const Fn fn = b.mod->function<Fn>(name);
    return fn != nullptr ? fn : b.mod->function_at<Fn>(address);
}

}  // namespace

void load(openrac::Mod& mod, RadiusOf radius, WalloperDamage damage, StrikeOf strike) {
    b.mod = &mod;
    b.pal = mod.version() == "pal";
    b.hero = b.pal ? 0x00189EA0 : 0x00189E20;
    b.radius = radius;
    b.walloper_damage = damage;
    b.strike = strike;
    b.ball = find<BallFn>(b.pal ? 0x00277DE8 : 0x00277F48);  // coll_process_hit
    b.line = find<LineFn>(b.pal ? 0x00276098 : 0x002761F8);  // CollLine
    if (b.ball == nullptr || b.line == nullptr || !mod.has_hook_entry()) {
        mod.warn("blast radius, wrench reach and Walloper hit size cannot be changed on this OpenRAC");
        b.ball = nullptr;
    } else {
        try {
            mod.on_moby_update(on_moby);
            b.gate = true;
        } catch (const openrac::Error& e) {
            mod.warn(std::string("blast radius and wrench reach cannot be changed, maybe because of another mod: ") + e.what());
        }
    }
    mod.hook<openrac::rac2::Hero_Update>([](auto original) { hero_update(original); });
}

void enable(const Enabled& what) {
    b.on = what;
    b.on.blasts = what.blasts && b.ball != nullptr;
    b.before.slot = -1;
    if (!what.strike) b.show.moby = 0;
}

}  // namespace blast
