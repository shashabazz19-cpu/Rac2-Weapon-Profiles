// SPDX-License-Identifier: MIT
#include "profile.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>
#include <system_error>

namespace profiles {
namespace fs = std::filesystem;
namespace {

std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

// Always with a point, whatever locale the game set.
std::optional<double> parse_number(const std::string& s) {
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double value = 0;
    if (!(in >> value) || !std::isfinite(value)) return std::nullopt;
    in >> std::ws;
    if (!in.eof()) return std::nullopt;
    return value;
}

std::string file_name(int slot) { return "Profile " + std::to_string(slot + 1) + ".txt"; }

std::optional<std::string> read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) return std::nullopt;
    return text;
}

// Through a second file, so a crash half way never leaves half a profile.
bool write_file(const fs::path& path, const std::string& text) {
    fs::path part = path;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) return false;
    }
    std::error_code error;
    fs::rename(part, path, error);
    return !error;
}

std::vector<fs::path> text_files(const fs::path& folder) {
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (it->is_regular_file(ignored) && it->path().extension() == ".txt") {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

bool is_slot_file(const fs::path& path) {
    for (int slot = 0; slot < kSlots; ++slot) {
        if (path.filename() == fs::path(file_name(slot))) return true;
    }
    return false;
}

}  // namespace

std::string label(int item, Stat stat) {
    if (item == 53 && stat == Stat::BlastRadius) return "Hit size %";
    if (item == kWrench && stat == Stat::BlastRadius) return "Reach %";
    if (item == kWrench && stat == Stat::BlastDamage) return "Hyper-strike damage";
    return info(stat).label;
}

std::optional<PercentLimits> radius_limits(int item, int version) {
    switch (item) {
        case 12:  // Bomb Glove
        case 14:  // Visibomb Gun
        case 24:  // Seeker Gun
        case 25:  // Hoverbomb Gun
        case 27:  // Minirocket Tube
        case 42:  // Gravity Bomb
        case 44:  // RYNO II
            return PercentLimits{25, 300};
        case 23:  // only the upgraded Pulse Rifle's bolts blow up
            return version >= 2 ? std::optional(PercentLimits{25, 300}) : std::nullopt;
        case 29:  // the upgraded Lava Gun no longer splashes
            return version == 1 ? std::optional(PercentLimits{25, 300}) : std::nullopt;
        case 53:  // Walloper
        case kWrench:
            return PercentLimits{50, 300};
        default:
            return std::nullopt;
    }
}

bool has_blast_damage(int item) {
    switch (item) {
        case kWrench: case 23: case 24: case 27: case 28: case 29: case 37: case 42: case 44:
            return true;
        default:
            return false;
    }
}

std::optional<PercentLimits> distance_limits(int item) {
    switch (item) {
        // The game deletes these rockets at a fixed distance from Ratchet, so only shorter works.
        case 27:
        case 44:
            return PercentLimits{25, 100};
        // The seeker only has a flight time.
        case 24:
            return PercentLimits{25, 300};
        default:
            return std::nullopt;
    }
}

double clamp_value(int item, Stat stat, double value, double original) {
    // The game's own value is always allowed, whatever the limits.
    const auto within = [&](double least, double most) {
        return std::clamp(value, std::min(least, original), std::max(most, original));
    };
    if (info(stat).width != Width::F32 && info(stat).width != Width::Own) value = std::round(value);
    switch (stat) {
        case Stat::Damage:
        case Stat::BlastDamage:
        case Stat::StrikeDamage:
            return within(0, 1000000);
        case Stat::FireRate:  // the game divides by it
            return within(0.1, 60);
        case Stat::ShotSpeed:  // the game divides by it, and a very fast shot flies through walls
            return within(original * 0.1, original * 5);
        case Stat::Distance: {
            const auto limits = distance_limits(item).value_or(PercentLimits{100, 100});
            return within(limits.least, limits.most);
        }
        case Stat::BlastRadius:
            return within(item == 53 || item == kWrench ? 50 : 25, 300);
        case Stat::StrikeSize:  // in the game's units; the Box Breaker reaches 15
            return within(0, 20);
        case Stat::StartAmmo:
            return within(0, 999);
        case Stat::MaxAmmo:  // the counters have three digits
            return within(1, 999);
        case Stat::Price:
            return within(1, 99999999);
        case Stat::AmmoPrice:
            return within(1, 65535);
        case Stat::Xp:  // the game keeps it times 32 in 32 bits
            return within(1, 1000000);
    }
    return original;
}

double step_value(int item, Stat stat, double value, double original, int direction) {
    double step = stat == Stat::StrikeSize ? 0.5 : 5.0;
    if (stat != Stat::StrikeSize && info(stat).width != Width::Percent && !(stat == Stat::StartAmmo && original <= 0)) {
        // The nearest 1, 2 or 5 times a power of ten to a twentieth of the original.
        const double raw = std::max(original * 0.05, 1e-6);
        const double power = std::pow(10.0, std::floor(std::log10(raw)));
        const double lead = raw / power;
        step = power * (lead < 1.5 ? 1 : lead < 3.5 ? 2 : lead < 7.5 ? 5 : 10);
        step = std::max(step, info(stat).width == Width::F32 || info(stat).width == Width::Own ? 0.1 : 1.0);
    }
    // To the next whole step, without the crumbs of adding tenths.
    const double steps = value / step;
    const double next = direction > 0 ? std::floor(steps + 1e-6) + 1 : std::ceil(steps - 1e-6) - 1;
    const double moved = std::round(next * step * 1000.0) / 1000.0;
    // Passing the original stops on it, so it can always be got back.
    if ((value < original && moved > original) || (value > original && moved < original)) {
        return clamp_value(item, stat, original, original);
    }
    return clamp_value(item, stat, moved, original);
}

std::string format_number(double value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.setf(std::ios::fixed);
    out.precision(3);
    out << value;
    std::string s = out.str();
    s.erase(s.find_last_not_of('0') + 1);
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}

std::string clean_name(const std::string& name) {
    std::string out;
    for (const char c : name) {
        // The game's font draws # % @ as pad buttons.
        if (c >= ' ' && c <= '~' && c != '#' && c != '%' && c != '@') out += c;
    }
    out = trim(out);
    return trim(out.substr(0, static_cast<std::size_t>(kNameMost)));
}

std::string to_text(const Profile& profile) {
    std::string out =
        "# A weapon profile of the Rac2 Weapon Profiles mod for OpenRAC.\n"
        "# Only what differs from the original balance is listed. V1 is the weapon as you buy it.\n"
        "# Stats:";
    for (const StatInfo& stat : kStats) out += std::string(" ") + stat.key;
    out += "\nname = " + profile.name + "\n";
    for (const Weapon& weapon : kWeapons) {
        int section = 0;
        for (const auto& [key, value] : profile.values) {
            if (key.item != weapon.item) continue;
            if (key.version != section) {
                section = key.version;
                out += std::string("\n[") + weapon.name + " V" + std::to_string(section) + "]\n";
            }
            out += std::string(info(key.stat).key) + " = " + format_number(value) + "\n";
        }
    }
    return out;
}

Profile from_text(const std::string& text, std::vector<std::string>& warnings) {
    Profile profile;
    std::istringstream in(text);
    std::string raw;
    int item = -1;
    int version = 0;
    int number = 0;
    while (std::getline(in, raw)) {
        ++number;
        // Notepad may put a byte order mark first.
        if (number == 1 && raw.rfind("\xEF\xBB\xBF", 0) == 0) raw.erase(0, 3);
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        const auto warn = [&](const std::string& why) {
            warnings.push_back("line " + std::to_string(number) + ": " + why);
        };
        if (line.front() == '[') {
            item = -1;
            for (const Weapon& weapon : kWeapons) {
                for (int v = 1; v <= 9; ++v) {
                    if (line == std::string("[") + weapon.name + " V" + std::to_string(v) + "]") {
                        item = weapon.item;
                        version = v;
                    }
                }
            }
            if (item < 0) warn("no such weapon: " + line);
            continue;
        }
        const auto equals = line.find('=');
        if (equals == std::string::npos) {
            warn("not a \"stat = number\" line");
            continue;
        }
        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));
        if (key == "name") {
            profile.name = clean_name(value);
            continue;
        }
        const auto stat = std::find_if(kStats.begin(), kStats.end(), [&](const StatInfo& s) {
            return key == s.key;
        });
        const auto parsed = parse_number(value);
        if (stat == kStats.end()) {
            warn("no such stat: " + key);
        } else if (!parsed) {
            warn("not a number: " + value);
        } else if (item < 0) {
            warn("a stat under no weapon");
        } else {
            profile.values[{item, version, static_cast<Stat>(stat - kStats.begin())}] = *parsed;
        }
    }
    return profile;
}

Store::Store(fs::path live, fs::path backup, Log log)
    : m_live(std::move(live)), m_backup(std::move(backup)), m_log(std::move(log)) {}

void Store::restore() {
    if (m_backup.empty() || !text_files(m_live).empty()) return;
    for (const fs::path& file : text_files(m_backup)) {
        std::error_code error;
        fs::copy_file(file, m_live / file.filename(), error);
        m_log(error ? "could not bring back a profile: " + error.message()
                    : "brought a profile back from the backup folder");
    }
}

void Store::load() {
    for (auto& slot : m_slots) slot.reset();
    std::error_code error;
    fs::create_directories(m_live, error);
    if (error) {
        m_log("the profiles folder cannot be made: " + error.message());
        return;
    }
    restore();

    const auto read = [&](const fs::path& path, int slot) {
        const auto text = read_file(path);
        if (!text) {
            m_log("cannot read a profile file");
            return false;
        }
        std::vector<std::string> warnings;
        Profile profile = from_text(*text, warnings);
        if (profile.name.empty()) profile.name = "Profile " + std::to_string(slot + 1);
        for (const std::string& warning : warnings) m_log(profile.name + ", " + warning);
        m_slots[static_cast<std::size_t>(slot)] = std::move(profile);
        return true;
    };

    // A slot whose file is there but cannot be read is not free: it must not be written over.
    for (int slot = 0; slot < kSlots; ++slot) {
        const fs::path path = m_live / file_name(slot);
        if (fs::exists(path, error)) read(path, slot);
    }
    for (const fs::path& file : text_files(m_live)) {
        if (is_slot_file(file)) continue;
        const int slot = free_slot();
        if (slot < 0) {
            m_log("no free slot for another profile file");
            break;
        }
        if (!read(file, slot)) continue;
        if (save(slot)) fs::remove(file, error);
    }
}

int Store::free_slot() const {
    for (int slot = 0; slot < kSlots; ++slot) {
        std::error_code error;
        if (!at(slot) && !fs::exists(m_live / file_name(slot), error)) return slot;
    }
    return -1;
}

void Store::write_copy(int slot, const std::string& text) {
    if (m_backup.empty()) return;
    std::error_code error;
    fs::create_directories(m_backup, error);
    if (error || !write_file(m_backup / file_name(slot), text)) {
        m_log("the profile's copy in the backup folder could not be written");
    }
}

bool Store::save(int slot) {
    const auto& profile = at(slot);
    if (!profile) return false;
    const std::string text = to_text(*profile);
    if (!write_file(m_live / file_name(slot), text)) {
        m_log("a profile could not be saved");
        return false;
    }
    write_copy(slot, text);
    return true;
}

bool Store::remove(int slot) {
    std::error_code error;
    fs::remove(m_live / file_name(slot), error);
    if (error) {
        m_log("a profile could not be deleted: " + error.message());
        return false;
    }
    at(slot).reset();
    const fs::path copy = m_backup / file_name(slot);
    if (!m_backup.empty() && fs::exists(copy, error)) {
        const fs::path deleted = m_backup / "Deleted";
        fs::create_directories(deleted, error);
        // A free name, so an earlier deleted profile is not written over.
        fs::path to = deleted / file_name(slot);
        for (int n = 2; fs::exists(to, error); ++n) {
            to = deleted / ("Profile " + std::to_string(slot + 1) + " (" + std::to_string(n) + ").txt");
        }
        fs::rename(copy, to, error);
        if (error) m_log("the deleted profile's copy could not be moved: " + error.message());
    }
    return true;
}

}  // namespace profiles
