// The profile's text, its numbers and its files.
#include "profile.h"

#include <chrono>
#include <fstream>

#include "check.h"

using namespace profiles;
namespace fs = std::filesystem;

static void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static void text() {
    Profile p;
    p.name = "Mine";
    p.values[{30, 1, Stat::Damage}] = 12.5;
    p.values[{30, 2, Stat::MaxAmmo}] = 300;
    p.values[{24, 1, Stat::Distance}] = 150;
    p.values[{12, 2, Stat::BlastRadius}] = 200;
    p.values[{27, 1, Stat::BlastDamage}] = 40;
    p.values[{27, 1, Stat::StartAmmo}] = 0;
    p.values[{kWrench, 3, Stat::StrikeSize}] = 6.5;
    p.values[{kWrench, 3, Stat::StrikeDamage}] = 90;
    std::vector<std::string> warnings;
    const Profile back = from_text(to_text(p), warnings);
    CHECK(warnings.empty());
    CHECK(back.name == "Mine");
    CHECK(back.values == p.values);

    // Notepad's line ends and byte order mark, and lines that mean nothing.
    const Profile odd = from_text(
        "\xEF\xBB\xBFname = A#B\r\n[Lancer V1]\r\ndamage = 5\r\nspeed = 1\r\nprice = many\r\n"
        "[Sword V1]\r\ndamage = 9\r\nhello\r\n", warnings);
    CHECK(odd.name == "AB");
    CHECK(odd.values.size() == 1);
    CHECK(odd.values.count({30, 1, Stat::Damage}) == 1);
    CHECK(warnings.size() == 5);
}

static void numbers() {
    // A step up and one down come back to the original, for every size of number.
    for (const double original : {0.5, 1.0, 7.0, 12.5, 333.0, 7500.0, 1500000.0}) {
        const Stat stat = original >= 1000 ? Stat::Price : Stat::Damage;
        const double up = step_value(30, stat, original, original, 1);
        const double down = step_value(30, stat, original, original, -1);
        CHECK(up > original);
        CHECK(down < original);
        CHECK(step_value(30, stat, up, original, -1) == original);
        CHECK(step_value(30, stat, down, original, 1) == original);
    }
    // The hyper-strike's blast starts from none, and comes back to it.
    CHECK(step_value(kWrench, Stat::StrikeSize, 0, 0, 1) == 0.5);
    CHECK(step_value(kWrench, Stat::StrikeSize, 0.5, 0, -1) == 0);
    CHECK(step_value(kWrench, Stat::StrikeSize, 0, 0, -1) == 0);
    CHECK(clamp_value(kWrench, Stat::StrikeSize, 99, 0) == 20);
    CHECK(clamp_value(kWrench, Stat::BlastRadius, 10, 100) == 50);
    // Limits never cut what the game itself has.
    CHECK(clamp_value(30, Stat::Damage, 1500000, 1500000) == 1500000);
    CHECK(clamp_value(30, Stat::MaxAmmo, 5000, 200) == 999);
    CHECK(clamp_value(30, Stat::FireRate, 0, 5) == 0.1);
    CHECK(clamp_value(27, Stat::Distance, 200, 100) == 100);
    CHECK(clamp_value(24, Stat::Distance, 200, 100) == 200);
    CHECK(!distance_limits(30));
    CHECK(clamp_value(12, Stat::BlastRadius, 900, 100) == 300);
    CHECK(clamp_value(53, Stat::BlastRadius, 10, 100) == 50);
    CHECK(step_value(12, Stat::BlastRadius, 100, 100, 1) == 105);
    CHECK(step_value(12, Stat::StartAmmo, 0, 0, 1) == 5);
    CHECK(!radius_limits(23, 1) && radius_limits(23, 2) && radius_limits(29, 1) && !radius_limits(29, 2));
    CHECK(format_number(12.5) == "12.5");
    CHECK(format_number(100) == "100");
}

static void files() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("rac2-profiles-" + std::to_string(stamp));
    const fs::path live = root / "live";
    const fs::path copy = root / "desk" / "Rac2 Weapon Profiles";
    const auto log = [](const std::string&) {};
    {
        Store store(live, copy, log);
        store.load();
        CHECK(store.free_slot() == 0);
        store.at(0) = Profile{"One", {{{30, 1, Stat::Damage}, 9}}};
        store.at(1) = Profile{"Two", {}};
        CHECK(store.save(0));
        CHECK(store.save(1));
        CHECK(fs::exists(copy / "Profile 1.txt"));
    }
    // The mod's folder lost: the copies come back.
    fs::remove_all(live);
    {
        Store store(live, copy, log);
        store.load();
        CHECK(store.at(0) && store.at(0)->name == "One" && store.at(0)->values.size() == 1);
        CHECK(store.at(1) && store.at(1)->name == "Two");
        // Deleted: gone from both, and kept in Deleted, twice over.
        CHECK(store.remove(1));
        store.at(1) = Profile{"Two again", {}};
        CHECK(store.save(1));
        CHECK(store.remove(1));
        CHECK(!fs::exists(live / "Profile 2.txt"));
        CHECK(!fs::exists(copy / "Profile 2.txt"));
        CHECK(fs::exists(copy / "Deleted" / "Profile 2.txt"));
        CHECK(fs::exists(copy / "Deleted" / "Profile 2 (2).txt"));
    }
    // A friend's file takes a free slot.
    write(live / "from a friend.txt", "name = Theirs\n[RYNO II V1]\ndamage = 1\n");
    {
        Store store(live, copy, log);
        store.load();
        CHECK(store.at(0) && store.at(0)->name == "One");
        CHECK(store.at(1) && store.at(1)->name == "Theirs");
        CHECK(!fs::exists(live / "from a friend.txt"));
        CHECK(fs::exists(live / "Profile 2.txt"));
        // The last one deleted stays deleted at the next start.
        CHECK(store.remove(0));
        CHECK(store.remove(1));
        Store again(live, copy, log);
        again.load();
        CHECK(!again.at(0) && !again.at(1));
    }
    // No second folder at all.
    {
        Store store(root / "alone", {}, log);
        store.load();
        store.at(0) = Profile{"Solo", {}};
        CHECK(store.save(0));
        CHECK(store.remove(0));
    }
    fs::remove_all(root);
}

int main() {
    text();
    numbers();
    files();
    return g_failures;
}
