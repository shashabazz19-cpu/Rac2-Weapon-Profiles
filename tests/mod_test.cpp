// The mod itself in a small game of the test's own: a weapon table, one level load, the pause pages
// and a rocket. The mod's source is included, so its insides can be reached.
#include "../src/mod.cpp"

#include <chrono>

#include "check.h"

static std::vector<std::uint8_t> g_ram(0x02000000);
static constexpr gaddr kTable = 0x00300000;
static constexpr gaddr kMobys = 0x00500000;
static constexpr gaddr kVars = 0x00600000;
static std::map<int, int> g_record;  // item -> its record now
static std::string g_setting = "original";
static std::string g_version = "ntsc";
static std::string g_dir;
static int g_level = -1;
static void* g_load_hook = nullptr;
static void* g_hero_hook = nullptr;
static openrac_moby_update_fn g_gate = nullptr;
static openrac_frame_fn g_frame = nullptr;
static void* g_frame_user = nullptr;
static openrac_weapon_fire_fn g_fire = nullptr;
struct Page {
    openrac_ui_fn fn;
    void* user;
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;
};
static std::vector<Page> g_pages;
static std::string g_asked;

template <class T> static void put(gaddr at, T v) { std::memcpy(g_ram.data() + at, &v, sizeof v); }
template <class T> static T get(gaddr at) { T v; std::memcpy(&v, g_ram.data() + at, sizeof v); return v; }
static gaddr rec(int record) { return kTable + static_cast<gaddr>(record) * kRecordSize; }

static void fill(int record, int previous, int next, float damage) {
    put<std::int32_t>(rec(record), 1);
    put<std::int16_t>(rec(record) + 0x4A, static_cast<std::int16_t>(next));
    put<std::int16_t>(rec(record) + 0x4C, static_cast<std::int16_t>(previous));
    put<float>(rec(record) + 0x50, 50.0f);
    put<float>(rec(record) + 0x54, 4.0f);
    put<float>(rec(record) + 0x70, damage);
    put<float>(rec(record) + 0x74, damage * 2);
    put<std::int32_t>(rec(record) + 0x80, 10000);
    put<std::uint16_t>(rec(record) + 0x88, 10);
    put<std::uint16_t>(rec(record) + 0x8E, 200);
    put<std::uint16_t>(rec(record) + 0x92, 150);
}

// ---- The game's hits: mobys as balls, its query and its queue ----

static constexpr gaddr kCol = 0x001BAF80;
static constexpr gaddr kList = 0x001BF000;
static constexpr gaddr kHits = 0x001BF200;
static constexpr gaddr kStack = 0x01F00000;
static constexpr int kSlots2 = 16;
static gaddr g_hero_record = 0x00189E20;
static int g_queries = 0;
static gaddr g_stack = kStack;

static gaddr moby(int slot) { return kMobys + static_cast<gaddr>(slot) * kMobySize; }

static int game_ball(gaddr position, int flags, gaddr skip, gaddr record, float radius) {
    CHECK(flags == 0 || flags == 1 || flags == 0x10);
    CHECK(record == 0);
    CHECK(position % 16 == 0);
    ++g_queries;
    int count = 0;
    for (int i = 0; i < kSlots2; ++i) {
        const gaddr m = moby(i);
        if (m == skip || get<std::uint8_t>(m + 0x20) >= 0x80 || get<std::uint16_t>(m + 0xAA) == 0) continue;
        float sum = 0;
        for (gaddr a = 0; a < 3; ++a) {
            const float d = get<float>(m + 0x10 + a * 4) - get<float>(position + a * 4);
            sum += d * d;
        }
        if (sum <= radius * radius) put<gaddr>(kList + 4 * static_cast<gaddr>(count++), m);
    }
    put<gaddr>(kList + 4 * static_cast<gaddr>(count), 0);
    put<float>(kCol + 0x20, 0.0f);  // as the game's does
    return count;
}

// The line ends at 2 along x.
static int game_line(int from, int to, int, int, int) {
    const auto start = get<float>(static_cast<gaddr>(from));
    const auto end = get<float>(static_cast<gaddr>(to));
    if (start > 2 || end < 2) return 0;
    put<float>(kCol + 0x20, 2.0f);
    put<float>(kCol + 0x24, get<float>(static_cast<gaddr>(from) + 4));
    put<float>(kCol + 0x28, get<float>(static_cast<gaddr>(from) + 8));
    return 1;
}

static void game_post(std::uint32_t target, std::uint32_t hit) {
    const auto old = get<std::uint8_t>(target + 0xA8);
    if (old != 0xFF && get<float>(kHits + old * 0x40u + 0x2C) > get<float>(hit + 0x1C)) return;
    const auto at = get<std::uint32_t>(kCol + 0x14);
    std::memcpy(g_ram.data() + kHits + at * 0x40 + 0x10, g_ram.data() + hit, 0x28);
    put<gaddr>(kHits + at * 0x40 + 0x38, target);
    put<std::uint8_t>(target + 0xA8, static_cast<std::uint8_t>(at));
    put<std::uint32_t>(kCol + 0x14, (at + 1) % 64);
}

// A hit the game's own code sends.
static void hurt(int target, int source, float damage, std::uint16_t source_class = 0) {
    constexpr gaddr at = 0x01E00000;
    std::memset(g_ram.data() + at, 0, 0x30);
    put<gaddr>(at + 0x10, moby(source));
    put<std::uint16_t>(at + 0x1A, source_class);
    put<float>(at + 0x1C, damage);
    game_post(moby(target), at);
}
// The damage waiting for a moby, 0 for none.
static float waiting(int slot) {
    const auto at = get<std::uint8_t>(moby(slot) + 0xA8);
    return at == 0xFF ? 0.0f : get<float>(kHits + at * 0x40u + 0x2C);
}

static void place(int slot, std::uint16_t oclass, float x, std::uint32_t flags = 0x4000) {
    const gaddr m = moby(slot);
    std::memset(g_ram.data() + m, 0, kMobySize);
    put<float>(m + 0x10, x);
    put<float>(m + 0x14, 100.0f);
    put<float>(m + 0x18, 100.0f);
    put<std::uint32_t>(m + 0x34, flags);
    put<gaddr>(m + 0x68, kVars + static_cast<gaddr>(slot) * 0x100);
    put<std::uint8_t>(m + 0xA8, 0xFF);
    put<std::uint16_t>(m + 0xAA, oclass);
    std::memset(g_ram.data() + kVars + static_cast<gaddr>(slot) * 0x100, 0, 0x100);
}

static int g_shown = 0;
static void (*g_hero_body)() = nullptr;
static void game_hero() { if (g_hero_body) g_hero_body(); }

// The game's level load: its table comes back as the disc has it.
static std::int32_t game_load(std::int32_t level, std::int32_t) {
    g_level = level;
    std::memset(g_ram.data() + kTable, 0, kRecords * kRecordSize);
    fill(30, 0, 60, 10);
    fill(60, 30, 0, 20);
    fill(44, 0, 0, 100);
    for (const int item : {12, 14, 23, 24, 25, 27, 29, 42}) {
        fill(item, 0, item + 60, 7);
        fill(item + 60, item, 0, 8);
        put<std::uint8_t>(rec(item + 60) + 4, 1);
    }
    fill(53, 0, 0, 7);
    fill(10, 0, 70, 4);
    fill(70, 10, 0, 6);
    put<gaddr>(kMobyTable, kMobys);
    return level;
}

static void event(int page, std::uint32_t kind, int item = -1, int value = 0, std::uint32_t tag = 0) {
    openrac_ui_event e{};
    e.size = sizeof e;
    e.kind = kind;
    e.item = item;
    e.value = value;
    e.tag = tag;
    g_pages[static_cast<std::size_t>(page)].fn(g_pages[static_cast<std::size_t>(page)].user, page, &e);
}

static openrac_api make_api() {
    openrac_api api{};
    api.size = sizeof api;
    api.api_major = OPENRAC_MOD_API_MAJOR;
    api.api_minor = OPENRAC_MOD_API_MINOR;
    api.game = "rac2";
    api.version = g_version.c_str();
    api.platform = "test";
    api.openrac_version = "test";
    api.memory = g_ram.data();
    api.log = [](openrac_mod*, int, const char*) {};
    api.fail = [](openrac_mod*, const char* why) { std::fprintf(stderr, "refused: %s\n", why); };
    api.setting_bool = [](openrac_mod*, const char*) { return 1; };
    api.setting_string = [](openrac_mod*, const char*) { return g_setting.c_str(); };
    api.setting_set_string = [](openrac_mod*, const char*, const char* v) -> int {
        g_setting = v;
        return OPENRAC_HOOK_OK;
    };
    api.on_settings = [](openrac_mod*, openrac_frame_fn, void*) -> int { return OPENRAC_HOOK_OK; };
    api.hook = [](openrac_mod*, const char* id, const char*, void* fn, void** original) -> int {
        if (std::string(id) == "rac2.level.load") {
            *original = reinterpret_cast<void*>(&game_load);
            g_load_hook = fn;
        } else {
            CHECK(std::string(id) == "rac2.player.update");
            *original = reinterpret_cast<void*>(&game_hero);
            g_hero_hook = fn;
        }
        return OPENRAC_HOOK_OK;
    };
    api.hook_entry = [](const char* id, const char* signature) -> void* {
        CHECK(std::string(id) == "rac2.combat.post_hit" && std::string(signature) == "void(u32,u32)");
        return reinterpret_cast<void*>(&game_post);
    };
    api.function = [](const char* name) -> void* {
        const std::string want = name;
        if (want == (g_version == "pal" ? "func_00277DE8" : "func_00277F48")) {
            return reinterpret_cast<void*>(&game_ball);
        }
        CHECK(want == (g_version == "pal" ? "func_00276098" : "func_002761F8"));
        return reinterpret_cast<void*>(&game_line);
    };
    api.on_moby_update = [](openrac_mod*, openrac_moby_update_fn fn, void*) -> int {
        g_gate = fn;
        return OPENRAC_HOOK_OK;
    };
    api.stack_push = [](std::uint32_t size, openrac_gaddr* saved) -> openrac_gaddr {
        *saved = g_stack;
        g_stack = (g_stack - size) & ~15u;
        return g_stack;
    };
    api.stack_pop = [](openrac_gaddr saved) { g_stack = saved; };
    api.on_frame = [](openrac_mod*, openrac_frame_fn fn, void* user) -> int {
        g_frame = fn;
        g_frame_user = user;
        return OPENRAC_HOOK_OK;
    };
    api.relocate_data = [](openrac_gaddr a) { return a; };
    api.relocate_level_data = [](int level, openrac_gaddr a) {
        CHECK(level == 0);
        return a;
    };
    api.moby_spawn_live = [](openrac_mod*, const openrac_spawn_live* shot) -> int {
        CHECK(shot->oclass == 1498 && shot->flags == OPENRAC_SPAWN_LIVE_DETONATE && shot->velocity[2] < 0);
        ++g_shown;
        place(9, 1498, shot->position[0]);
        put<gaddr>(moby(9) + 0x64, 0x1000);
        return 9;
    };
    api.loaded_level = [] { return g_level; };
    api.data_dir = [](openrac_mod*) { return g_dir.c_str(); };
    api.weapon_record = [](openrac_mod*, std::int32_t item) -> openrac_gaddr {
        if (g_level < 0) return 0;
        const auto it = g_record.find(item);
        return rec(it == g_record.end() ? item : it->second);
    };
    api.on_weapon_fire = [](openrac_mod*, openrac_weapon_fire_fn fn, void*) -> int {
        g_fire = fn;
        return OPENRAC_HOOK_OK;
    };
    api.ui_page = [](openrac_mod*, std::uint32_t, openrac_ui_fn fn, void* user) -> int {
        g_pages.push_back({fn, user, {}, {}});
        return static_cast<int>(g_pages.size()) - 1;
    };
    api.ui_pause_item = [](openrac_mod*, const char*, int) -> int { return OPENRAC_HOOK_OK; };
    api.ui_set = [](openrac_mod*, int page, const openrac_ui_content* c) -> int {
        CHECK(c->item_count <= OPENRAC_UI_ITEMS_MAX);
        Page& p = g_pages[static_cast<std::size_t>(page)];
        p.title = c->title;
        p.rows.clear();
        for (std::uint32_t i = 0; i < c->item_count; ++i) {
            const openrac_ui_item& item = c->items[i];
            p.rows.push_back({item.label, item.choice_count ? item.choices[item.choice] : ""});
        }
        return OPENRAC_HOOK_OK;
    };
    api.ui_open = [](openrac_mod*, int page) -> int {
        if (page >= 0) event(page, OPENRAC_UI_SHOW);
        return OPENRAC_HOOK_OK;
    };
    api.ui_confirm = [](openrac_mod*, int, const char* q, std::uint32_t) -> int {
        g_asked = q;
        return OPENRAC_HOOK_OK;
    };
    return api;
}

static std::string row(int page, const std::string& label) {
    for (const auto& r : g_pages[static_cast<std::size_t>(page)].rows) {
        if (r.first == label) return r.second;
    }
    return "none";
}

static int row_index(int page, const std::string& label) {
    const auto& rows = g_pages[static_cast<std::size_t>(page)].rows;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].first == label) return static_cast<int>(i);
    }
    return -1;
}

static std::vector<std::uint8_t> table_now() {
    return {g_ram.begin() + kTable, g_ram.begin() + kTable + kRecords * kRecordSize};
}

// ---- Blasts ----

// One shot of a weapon doing its blast in one update.
struct Blast {
    std::uint16_t oclass;
    int item;
    int version;
    float radius;                // the game's
    float centre;                // where it is, along x
    float damage;                // what its hits carry
    void (*before)(gaddr, gaddr);  // makes the shot, and its update; the moby and its pvars
    void (*update)(gaddr, gaddr);
};
static void dies(gaddr m, gaddr) { put<std::uint8_t>(m + 0x20, 0x80); }
static void none(gaddr, gaddr) {}
static void dies_struck(gaddr m, gaddr) {
    put<std::uint8_t>(m + 0x20, 0x80);
    put<std::uint8_t>(m + 0xBC, 1);
}
static const Blast kBlasts[] = {
    // The Bomb Glove's first tick, and a later one: 9 of 15 ticks (12 on PAL) of the way.
    {0x79, 12, 1, 0.5f, 10, 7, none, [](gaddr m, gaddr) { put<std::uint8_t>(m + 0x20, 1); }},
    {0x79, 12, 2, 1.0f, 10, 8, none, [](gaddr m, gaddr) { put<std::uint8_t>(m + 0x20, 1); }},
    {0x79, 12, 1, -1.0f, 10, 7,
     [](gaddr m, gaddr) { put<std::uint8_t>(m + 0x20, 1); put<std::uint8_t>(m + 0xBC, 9); },
     [](gaddr m, gaddr) { put<std::uint8_t>(m + 0xBC, 10); }},
    {0x5DA, 27, 1, 4, 10, 14, none, dies_struck},
    {0x5DA, 27, 2, 3, 10, 16, none, dies_struck},
    {0xED7, 44, 1, 4, 10, 200, none, dies_struck},
    {0xD01, 24, 1, 2, 10, 14, none, dies},
    {0x5D8, 25, 1, 6, 10, 33, [](gaddr, gaddr v) { put<float>(v + 0x18, 33.0f); }, dies},
    {0xCE5, 42, 1, -2.0f, 10, 14,
     [](gaddr m, gaddr v) { put<std::uint8_t>(m + 0x20, 1); put<std::int32_t>(v + 0x14, 5); }, none},
    {0xC06, 42, 2, -3.0f, 10, 16,
     [](gaddr m, gaddr v) { put<std::uint8_t>(m + 0x20, 1); put<std::int32_t>(v + 0x14, 5); }, none},
    {0xAC, 14, 1, 4, 10, 7, [](gaddr, gaddr v) { put<std::int32_t>(v + 0x10, 500); },
     [](gaddr, gaddr v) { put<std::int32_t>(v + 0x10, -1); }},
    // The bolt flies from 1 to 3 and the line is cut at 2.
    {0xCF7, 23, 2, 2, 2, 16, [](gaddr m, gaddr) { put<float>(m + 0x10, 1.0f); },
     [](gaddr m, gaddr) { put<float>(m + 0x10, 3.0f); put<std::uint8_t>(m + 0x20, 2); }},
};

static float radius_of(const Blast& t) {
    const bool pal = g_version == "pal";
    if (t.radius == -1.0f) return 0.5f + 2.0f * 9 / (pal ? 12 : 15);
    if (t.radius == -2.0f) return (1 - 5.0f / (pal ? 17 : 20)) * 6;
    if (t.radius == -3.0f) return (1 - 5.0f / (pal ? 17 : 20)) * 8;
    return t.radius;
}

static void blasts() {
    constexpr int kShot = 1, kNear = 2, kEdge = 3, kFar = 4, kOut = 5, kCrate = 6;
    auto& values = s.store->at(s.active)->values;
    for (const Blast& t : kBlasts) {
        for (const double percent : {100.0, 200.0, 50.0}) {
            values.clear();
            if (percent != 100) values[{t.item, t.version, Stat::BlastRadius}] = percent;
            values[{30, 1, Stat::Damage}] = 11;  // something else is changed too
            apply();
            g_record[t.item] = t.version == 1 ? t.item : t.item + 60;
            const float r = radius_of(t);
            std::memset(g_ram.data() + kMobys, 0, kSlots2 * kMobySize);
            place(0, 1, t.centre + r * 1.5f);  // Ratchet himself, in the ring
            place(kShot, t.oclass, t.centre);
            place(kNear, 500, t.centre + r * 0.3f);
            place(kEdge, 500, t.centre + r * 0.8f);
            place(kFar, 500, t.centre + r * 1.8f);
            place(kOut, 500, t.centre + r * 2.2f);
            place(kCrate, 500, t.centre + r * 1.6f, 0);  // takes no hits
            put<gaddr>(g_hero_record + 0x2290, moby(0));
            put<float>(g_hero_record + 0x80, 500.0f);
            put<gaddr>(kCol + 0x18, 0x1234);
            t.before(moby(kShot), kVars + kShot * 0x100);
            g_queries = 0;
            CHECK(g_gate(nullptr, kShot, OPENRAC_MOBY_BEFORE) == 0);
            t.update(moby(kShot), kVars + kShot * 0x100);
            hurt(kNear, kShot, t.damage);
            hurt(kEdge, kShot, t.damage);
            put<float>(kCol + 0x20, 77.0f);
            g_gate(nullptr, kShot, OPENRAC_MOBY_AFTER);
            const bool ok = waiting(0) == 0 && waiting(kNear) == t.damage
                            && waiting(kEdge) == (percent == 50 ? 0.0f : t.damage)
                            && waiting(kFar) == (percent == 200 ? t.damage : 0.0f) && waiting(kOut) == 0
                            && waiting(kCrate) == 0 && waiting(kShot) == 0;
            CHECK(ok);
            if (!ok) std::fprintf(stderr, "  class %x v%d at %g%%\n", t.oclass, t.version, percent);
            // The game's own finding is as it left it, and nothing is asked when nothing changes.
            CHECK(get<float>(kCol + 0x20) == 77.0f && get<gaddr>(kCol + 0x18) == 0x1234u);
            CHECK((g_queries == 0) == (percent == 100));
            CHECK(g_stack == kStack);
            if (percent == 200) {
                const gaddr hit = kHits + get<std::uint8_t>(moby(kFar) + 0xA8) * 0x40u;
                CHECK(get<gaddr>(hit + 0x20) == moby(kShot));
                CHECK(std::fabs(get<float>(hit + 0x10) - 1) < 0.001f);  // away from the blast
            }
            // Another update without a blast: nothing.
            g_queries = 0;
            place(kShot, t.oclass, t.centre);
            g_gate(nullptr, kShot, OPENRAC_MOBY_BEFORE);
            g_gate(nullptr, kShot, OPENRAC_MOBY_AFTER);
            // (The Gravity Bomb's blast always is one.)
            CHECK(t.item == 42 || g_queries == 0);
        }
        g_record.erase(t.item);
    }
}

// The Lava Gun: a blob strikes one enemy and splashes its neighbours, in the gun's own update.
static void lava() {
    auto& values = s.store->at(s.active)->values;
    for (const double percent : {200.0, 50.0}) {
        values.clear();
        values[{29, 1, Stat::BlastRadius}] = percent;
        apply();
        std::memset(g_ram.data() + kMobys, 0, kSlots2 * kMobySize);
        place(1, 0x5C9, 10);
        put<float>(kVars + 0x100, 10.5f);  // the nozzle
        put<float>(kVars + 0x104, 100.0f);
        put<float>(kVars + 0x108, 100.0f);
        place(2, 500, 10.6f);  // at the nozzle: the stream's
        place(3, 500, 30);     // the blob's
        place(4, 500, 31);
        place(5, 500, 32.5f);
        place(6, 500, 12.5f);  // near the one at the nozzle, not splashed
        g_gate(nullptr, 1, OPENRAC_MOBY_BEFORE);
        hurt(2, 1, 7);
        hurt(3, 1, 7);
        hurt(3, 1, 14);
        hurt(4, 1, 14);
        g_gate(nullptr, 1, OPENRAC_MOBY_AFTER);
        CHECK(waiting(2) == 7 && waiting(3) == 14 && waiting(6) == 0);
        CHECK(waiting(4) == (percent == 50 ? 0 : 14));
        CHECK(waiting(5) == (percent == 50 ? 0 : 14));
    }
}

static void walloper() {
    auto& values = s.store->at(s.active)->values;
    const auto hero_update = reinterpret_cast<void (*)()>(g_hero_hook);
    const bool pal = g_version == "pal";
    // The game's swing: 3.0 to what is near, and its timer goes on.
    g_hero_body = [] {
        hurt(2, 0, 3.0f, 0xB4);
        hurt(3, 0, 3.0f, 0xB4);
        put<std::int32_t>(g_hero_record + 0x1B8, get<std::int32_t>(g_hero_record + 0x1B8) + 1);
    };
    const auto swing = [&](int tick) {
        std::memset(g_ram.data() + kMobys, 0, kSlots2 * kMobySize);
        place(0, 1, 100);
        place(1, 0xB4, 100.5f);
        place(2, 500, 100.6f);
        place(3, 500, 101.5f);
        place(4, 500, 102.8f);
        for (gaddr a = 0; a < 3; ++a) put<float>(g_hero_record + 0x80 + a * 4, 100.0f);
        put<float>(g_hero_record + 0x98, 0.0f);
        put<gaddr>(g_hero_record + 0x1220, moby(1));
        put<gaddr>(g_hero_record + 0x2290, moby(0));
        put<std::int32_t>(g_hero_record + 0x2294, 0x1F);
        put<std::int32_t>(g_hero_record + 0x1B8, tick);
        hero_update();
    };
    const auto expect = [&](float close, float edge, float away) {
        CHECK(waiting(0) == 0 && waiting(1) == 0);
        CHECK(waiting(2) == close && waiting(3) == edge && waiting(4) == away);
    };
    values.clear();
    apply();
    swing(12);
    expect(3, 3, 0);
    values[{53, 1, Stat::Damage}] = 50;
    apply();
    swing(12);
    expect(50, 50, 0);
    values[{53, 1, Stat::BlastRadius}] = 200;
    apply();
    for (const int tick : pal ? std::vector<int>{9, 17} : std::vector<int>{11, 21}) {
        swing(tick);
        expect(50, 50, 50);
    }
    for (const int tick : pal ? std::vector<int>{8, 18} : std::vector<int>{10, 22}) {
        swing(tick);
        expect(50, 50, 0);
    }
    values[{53, 1, Stat::BlastRadius}] = 50;
    apply();
    swing(12);
    expect(50, 0, 0);
    // The table keeps the game's number, and other states are left alone.
    CHECK(get<float>(rec(53) + 0x70) == 7);
    g_hero_body = [] {};
    put<std::int32_t>(g_hero_record + 0x2294, 0);
    g_queries = 0;
    hero_update();
    CHECK(g_queries == 0);
    g_hero_body = nullptr;
}

// ---- The wrench ----

// Ratchet at 100 with the wrench (slot 1) out along x, its tip at 101.5.
static void hold_wrench(std::int32_t state, std::int32_t mode, float frame) {
    std::memset(g_ram.data() + kMobys, 0, kSlots2 * kMobySize);
    place(0, 1, 100);
    place(1, 0x47, 100.5f);
    const auto vec = [](gaddr at, float x) {
        put<float>(g_hero_record + at, x);
        put<float>(g_hero_record + at + 4, 100.0f);
        put<float>(g_hero_record + at + 8, 100.0f);
    };
    vec(0x80, 100);
    for (const gaddr at : {0xB60u, 0xB80u}) vec(at, 100.3f);
    for (const gaddr at : {0xB70u, 0xB90u}) vec(at, 101.5f);
    put<float>(g_hero_record + 0x98, 0.0f);
    put<gaddr>(g_hero_record + 0x1220, moby(1));
    put<gaddr>(g_hero_record + 0x2290, moby(0));
    put<std::int32_t>(g_hero_record + 0x2294, state);
    put<std::int32_t>(g_hero_record + 0x229C, mode);
    put<std::int16_t>(g_hero_record + 0xBFC, 2);
    put<std::int32_t>(g_hero_record + 0xC2C, 0);
    put<float>(g_hero_record + 0xC38, frame);
    put<std::int32_t>(0x0025D990 + 2 * 0x2C + 0x1C, 5);
    put<std::int32_t>(0x0025D990 + 2 * 0x2C + 0x20, 30);
}

static void wrench() {
    auto& values = s.store->at(s.active)->values;
    const auto swing = [&](double percent, std::int32_t state, float frame, float own) {
        values.clear();
        values[{10, 1, Stat::BlastRadius}] = percent;
        apply();
        hold_wrench(state, 6, frame);
        place(2, 500, 100.9f);
        place(3, 500, 101.6f);
        place(4, 500, 102.6f);
        place(5, 500, 98.5f);  // behind him
        g_gate(nullptr, 1, OPENRAC_MOBY_BEFORE);
        if (own > 0) {
            hurt(2, 1, own, 0x47);
            hurt(3, 1, own, 0x47);
        }
        g_gate(nullptr, 1, OPENRAC_MOBY_AFTER);
        CHECK(waiting(0) == 0 && waiting(1) == 0 && waiting(5) == 0);
    };
    const auto expect = [](float close, float edge, float away) {
        CHECK(waiting(2) == close && waiting(3) == edge && waiting(4) == away);
    };
    swing(100, 0x13, 10, 4);
    expect(4, 4, 0);
    swing(200, 0x13, 10, 4);
    expect(4, 4, 4);
    swing(200, 0x14, 10, 8);  // the hyper-strike has its own damage
    expect(8, 8, 8);
    swing(50, 0x13, 10, 4);
    expect(4, 0, 0);
    swing(200, 0x13, 3, 0);  // before the frames that hit, and after them
    expect(0, 0, 0);
    swing(200, 0x13, 31, 0);
    expect(0, 0, 0);
    // Thrown: 0.9 around it.
    for (const double percent : {200.0, 50.0}) {
        values[{10, 1, Stat::BlastRadius}] = percent;
        apply();
        hold_wrench(0, 0, 0);
        place(1, 0x47, 110);
        place(2, 500, 110.3f);
        place(3, 500, 110.8f);
        place(4, 500, 111.5f);
        put<std::uint8_t>(moby(1) + 0x20, 10);
        g_gate(nullptr, 1, OPENRAC_MOBY_BEFORE);
        hurt(2, 1, 4, 1);
        hurt(3, 1, 4, 1);
        g_gate(nullptr, 1, OPENRAC_MOBY_AFTER);
        expect(4, percent == 50 ? 0.0f : 4.0f, percent == 50 ? 0.0f : 4.0f);
    }

    // The hyper-strike's blast: once, as it lands.
    const auto hero_update = reinterpret_cast<void (*)()>(g_hero_hook);
    const auto land = [&] {
        hold_wrench(0x14, 6, 20);
        place(2, 500, 104);
        place(3, 500, 106);
        place(4, 500, 108);
        put<float>(moby(9) + 0x10, 0);
        g_shown = 0;
        hero_update();
        CHECK(waiting(2) == 0 && g_shown == 0);
        put<float>(g_hero_record + 0xC38, 26.0f);
        hero_update();
    };
    values.clear();
    apply();
    land();
    expect(0, 0, 0);
    CHECK(g_shown == 0);
    values[{10, 1, Stat::StrikeSize}] = 5;
    apply();
    land();
    expect(8, 8, 0);  // as strong as the strike itself
    CHECK(waiting(0) == 0 && g_shown == 1);
    // The explosion shown hurts nobody, and what was waiting still does.
    hurt(4, 1, 3);
    g_gate(nullptr, 9, OPENRAC_MOBY_BEFORE);
    hurt(2, 9, 50);
    hurt(2, 9, 60);
    hurt(5, 9, 50);
    hurt(4, 9, 60);
    put<std::uint8_t>(moby(9) + 0x20, 0x80);
    g_gate(nullptr, 9, OPENRAC_MOBY_AFTER);
    expect(8, 8, 3);
    CHECK(waiting(5) == 0);
    // Not again in the same strike, and the next rocket is a real one.
    hero_update();
    CHECK(g_shown == 1);
    place(9, 1498, 100);
    g_gate(nullptr, 9, OPENRAC_MOBY_BEFORE);
    hurt(2, 9, 60);
    g_gate(nullptr, 9, OPENRAC_MOBY_AFTER);
    CHECK(waiting(2) == 60);
    // Its own damage; and one Ratchet has just hurt is hurt by the wrench, or the game would skip it.
    values[{10, 1, Stat::StrikeDamage}] = 90;
    apply();
    hold_wrench(0x14, 6, 20);
    hero_update();
    place(2, 500, 104, 0x4020);
    place(3, 500, 105);
    put<gaddr>(kVars + 0x200, kVars + 0x280);
    put<gaddr>(kVars + 0x298, moby(0));
    put<std::int16_t>(kVars + 0x29C, 4);
    put<float>(g_hero_record + 0xC38, 26.0f);
    hero_update();
    CHECK(waiting(2) == 90 && waiting(3) == 90);
    CHECK(get<gaddr>(kHits + get<std::uint8_t>(moby(2) + 0xA8) * 0x40u + 0x20) == moby(1));
    CHECK(get<gaddr>(kHits + get<std::uint8_t>(moby(3) + 0xA8) * 0x40u + 0x20) == moby(0));
    CHECK(g_stack == kStack);
}

int main(int argc, char** argv) {
    if (argc > 1) g_version = argv[1];
    if (g_version == "pal") g_hero_record = 0x00189EA0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("rac2-mod-" + g_version + std::to_string(stamp));
    fs::create_directories(root / "Desktop");
    g_dir = (root / "data").string();
    // The copies must not go to the desktop of whoever runs the test.
#ifndef _WIN32
    setenv("HOME", root.string().c_str(), 1);
#endif
    openrac_api api = make_api();
#ifdef _WIN32
    api.setting_bool = [](openrac_mod*, const char*) { return 0; };
#endif
    CHECK(openrac_mod_load(&api, reinterpret_cast<openrac_mod*>(&api)) == 0);
    CHECK(g_load_hook != nullptr && g_pages.size() == 3 && g_hero_hook != nullptr && g_gate != nullptr);
    if (g_failures) return g_failures;
    const auto load_level = reinterpret_cast<std::int32_t (*)(std::int32_t, std::int32_t)>(g_load_hook);

    // Original: the table is the disc's, bit for bit.
    CHECK(load_level(1, 0) == 1);
    const auto disc = table_now();
    CHECK(get<float>(rec(30) + 0x70) == 10.0f);

    // Add: a copy of the original, active, saved, with nothing changed yet.
    event(0, OPENRAC_UI_SHOW);
    CHECK(row(0, "Profile") == "Original");
    event(0, OPENRAC_UI_CHOOSE, ROW_ADD);
    CHECK(g_setting == "slot_1");
    CHECK(fs::exists(root / "data" / "profiles" / "Profile 1.txt"));
    CHECK(table_now() == disc);
    CHECK(row(1, "Weapon") == "Lancer");
    CHECK(row(1, "Version") == "V1 of 2");
    CHECK(row(1, "Damage") == "10");
    CHECK(row(1, "Shot distance %") == "none");
    CHECK(row(1, "XP to upgrade") == "none");

    // Edit: the number changes in the game at once, its second damage and its start ammo with it.
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Damage"), 2);
    CHECK(get<float>(rec(30) + 0x70) == 10.5f);
    CHECK(get<float>(rec(30) + 0x74) == 21.0f);
    CHECK(row(1, "Damage") == "10.5 *");
    CHECK(row(1, "Blast damage") == "none" && row(1, "Blast radius %") == "none");
    CHECK(row(1, "Max ammo") == "none" && row(1, "Stats") == "Combat");
    event(1, OPENRAC_UI_CHANGE, 2, 2);
    CHECK(row(1, "Damage") == "none" && row(1, "Stats") == "Ammo and prices");
    CHECK(row(1, "Starting ammo") == "150");
    for (int n = 0; n < 10; ++n) event(1, OPENRAC_UI_CHANGE, row_index(1, "Max ammo"), 0);
    CHECK(get<std::uint16_t>(rec(30) + 0x8E) == 100);
    CHECK(get<std::uint16_t>(rec(30) + 0x92) == 100);
    // Starting ammo: a number of its own, never over the max.
    CHECK(row(1, "Starting ammo") == "100");
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Starting ammo"), 2);
    CHECK(row(1, "Starting ammo") == "100");
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Starting ammo"), 0);
    CHECK(get<std::uint16_t>(rec(30) + 0x92) == 95);
    CHECK(row(1, "Starting ammo") == "95 *");
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Starting ammo"), 2);
    CHECK(get<std::uint16_t>(rec(30) + 0x92) == 100);
    event(1, OPENRAC_UI_CHANGE, 2, 0);
    CHECK(get<float>(rec(60) + 0x70) == 20.0f);
    event(1, OPENRAC_UI_CHANGE, 1, 2);
    CHECK(row(1, "Version") == "V2 of 2");
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Damage"), 2);
    CHECK(get<float>(rec(60) + 0x70) == 21.0f);
    event(1, OPENRAC_UI_BACK);

    // The next load, with the Lancer upgraded: the disc's table, then the profile again.
    g_record[30] = 60;
    load_level(1, 0);
    CHECK(get<float>(rec(30) + 0x70) == 10.5f);
    CHECK(get<float>(rec(60) + 0x70) == 21.0f);
    load_level(2, 0);
    CHECK(get<std::uint16_t>(rec(30) + 0x8E) == 100);

    // Back to Original in the same level: bit for bit again.
    event(0, OPENRAC_UI_CHANGE, ROW_PROFILE, 0);
    CHECK(g_setting == "original");
    CHECK(table_now() == disc);
    event(0, OPENRAC_UI_CHANGE, ROW_PROFILE, 1);
    CHECK(get<float>(rec(60) + 0x70) == 21.0f);

    // RYNO II's distance at 50%: 60 units at 2 a tick is 30 ticks, so 15.
    s.store->at(0)->values[{44, 1, Stat::Distance}] = 50;
    put<std::uint16_t>(kMobys + 5 * kMobySize + kMobyClass, 3799);
    put<gaddr>(kMobys + 5 * kMobySize + kMobyVars, kVars);
    put<std::int16_t>(kVars + 0x24, 300);
    openrac_weapon_shot shot{};
    shot.size = sizeof shot;
    shot.item = 44;
    shot.slot = 5;
    shot.oclass = 3799;
    shot.speed = 2;
    g_fire(nullptr, &shot);
    CHECK(get<std::int16_t>(kVars + 0x24) == 15);

    // Blast damage goes with the damage until it has a number of its own.
    auto& values = s.store->at(0)->values;
    values[{27, 1, Stat::Damage}] = 14;
    apply();
    CHECK(get<float>(rec(27) + 0x74) == 28.0f);
    while (row(1, "Weapon") != "Minirocket Tube") event(1, OPENRAC_UI_CHANGE, 0, 2);
    CHECK(row(1, "Blast damage") == "28");
    CHECK(row(1, "Blast radius %") == "100");
    CHECK(row(1, "Shot distance %") == "100");
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Blast damage"), 2);
    CHECK(row(1, "Blast damage") == "29 *");
    CHECK(get<float>(rec(27) + 0x74) == 29.0f);
    CHECK(get<float>(rec(27) + 0x70) == 14.0f);
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Damage"), 2);
    CHECK(get<float>(rec(27) + 0x74) == 29.0f);
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Blast radius %"), 2);
    CHECK(row(1, "Blast radius %") == "105 *");
    event(1, OPENRAC_UI_CHOOSE, row_index(1, "Reset this version"));
    CHECK(get<float>(rec(27) + 0x74) == 14.0f && row(1, "Blast radius %") == "100");
    while (row(1, "Weapon") != "Walloper") event(1, OPENRAC_UI_CHANGE, 0, 2);
    CHECK(row(1, "Damage") == "3" && row(1, "Hit size %") == "100");

    event(1, OPENRAC_UI_CHANGE, 0, 2);
    CHECK(row(1, "Weapon") == "OmniWrench" && row(1, "Damage") == "4" && row(1, "Reach %") == "100");
    CHECK(row(1, "Hyper-strike damage") == "8" && row(1, "Shots a second") == "none");
    CHECK(row(1, "Strike blast size") == "Off" && row(1, "Strike blast damage") == "8");
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Damage"), 2);
    CHECK(get<float>(rec(10) + 0x70) > 4 && row(1, "Hyper-strike damage") == row(1, "Strike blast damage"));
    event(1, OPENRAC_UI_CHANGE, row_index(1, "Strike blast size"), 2);
    CHECK(row(1, "Strike blast size") == "0.5 *");
    event(1, OPENRAC_UI_CHANGE, 2, 2);
    CHECK(row(1, "Weapon price") == "none" && row(1, "Max ammo") == "none");
    event(1, OPENRAC_UI_CHANGE, 2, 0);
    event(1, OPENRAC_UI_CHOOSE, row_index(1, "Reset this version"));
    CHECK(row(1, "Strike blast size") == "Off" && get<float>(rec(10) + 0x70) == 4);

    const auto kept = values;
    blasts();
    lava();
    walloper();
    wrench();
    values = kept;
    apply();

    // Rename: the first letter of "Custom 1" one on.
    event(0, OPENRAC_UI_CHOOSE, ROW_RENAME);
    event(2, OPENRAC_UI_CHANGE, 1, 2);
    event(2, OPENRAC_UI_BACK);
    CHECK(s.store->at(0)->name == "Dustom 1");
    CHECK(row(0, "Profile") == "Dustom 1");

    // Delete, answered no, then yes.
    event(0, OPENRAC_UI_CHOOSE, ROW_DELETE);
    CHECK(g_asked == "Delete Dustom 1?");
    event(0, OPENRAC_UI_ANSWER, -1, 0, kAskDelete);
    CHECK(s.store->at(0).has_value());
    event(0, OPENRAC_UI_ANSWER, -1, 1, kAskDelete);
    CHECK(!s.store->at(0));
    CHECK(g_setting == "original");
    CHECK(table_now() == disc);
    CHECK(!fs::exists(root / "data" / "profiles" / "Profile 1.txt"));

    g_frame(g_frame_user);
    fs::remove_all(root);
    return g_failures;
}
