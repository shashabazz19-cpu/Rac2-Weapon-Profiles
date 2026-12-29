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

// The game's level load: its table comes back as the disc has it.
static std::int32_t game_load(std::int32_t level, std::int32_t) {
    g_level = level;
    std::memset(g_ram.data() + kTable, 0, kRecords * kRecordSize);
    fill(30, 0, 60, 10);
    fill(60, 30, 0, 20);
    fill(44, 0, 0, 100);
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
    api.hook = [](openrac_mod*, const char*, const char*, void* fn, void** original) -> int {
        *original = reinterpret_cast<void*>(&game_load);
        g_load_hook = fn;
        return OPENRAC_HOOK_OK;
    };
    api.on_frame = [](openrac_mod*, openrac_frame_fn fn, void* user) -> int {
        g_frame = fn;
        g_frame_user = user;
        return OPENRAC_HOOK_OK;
    };
    api.relocate_data = [](openrac_gaddr a) { return a; };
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

int main() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("rac2-mod-" + std::to_string(stamp));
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
    CHECK(g_load_hook != nullptr && g_pages.size() == 3);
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
    for (int n = 0; n < 10; ++n) event(1, OPENRAC_UI_CHANGE, row_index(1, "Max ammo"), 0);
    CHECK(get<std::uint16_t>(rec(30) + 0x8E) == 100);
    CHECK(get<std::uint16_t>(rec(30) + 0x92) == 100);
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
