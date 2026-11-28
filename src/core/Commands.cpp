// MotionBlur for LeviLamina - client command and hotkey parsing.

#include "core/Commands.hpp"

#include "core/Config.hpp"

#include <cctype>
#include <string>
#include <vector>

namespace mblur {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::vector<std::string> splitWords(std::string_view s) {
    std::vector<std::string> out;
    std::string              cur;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) out.push_back(lower(cur)), cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(lower(cur));
    return out;
}

bool parsePercent(std::string const& s, int& out) {
    if (s.empty() || s.size() > 3) return false;
    int n = 0;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        n = n * 10 + (c - '0');
    }
    out = n;
    return true;
}

} // namespace

ParsedCommand parseCommand(std::string_view text) {
    text = trim(text);
    if (text.empty() || (text.front() != '/' && text.front() != '.')) return {};
    text.remove_prefix(1);

    auto words = splitWords(text);
    if (words.empty() || (words[0] != "motionblur" && words[0] != "mblur")) return {};
    if (words.size() == 1) return {CommandKind::Status, {}};

    std::string const& arg = words[1];
    if (arg == "strength" || arg == "s") {
        if (words.size() != 3) return {CommandKind::Invalid, "Usage: /mblur strength <0-90>"};
        int value = 0;
        if (!parsePercent(words[2], value) || value > kMaxStrength) {
            return {CommandKind::Invalid, "Strength must be a whole number from 0 to 90"};
        }
        return {CommandKind::Strength, {}, value};
    }
    if (words.size() > 2) return {CommandKind::Invalid, "Too many arguments. Try /mblur help"};
    if (arg == "status") return {CommandKind::Status, {}};
    if (arg == "on" || arg == "enable") return {CommandKind::On, {}};
    if (arg == "off" || arg == "disable") return {CommandKind::Off, {}};
    if (arg == "toggle") return {CommandKind::Toggle, {}};
    if (arg == "reload") return {CommandKind::Reload, {}};
    if (arg == "help" || arg == "?") return {CommandKind::Help, {}};
    return {CommandKind::Invalid, "Unknown subcommand '" + arg + "'. Try /mblur help"};
}

Hotkey parseHotkey(std::string_view text) {
    Hotkey      key{};
    std::string s = lower(trim(text));
    if (s.empty() || s == "none" || s == "unbound") return key;

    std::vector<std::string> parts;
    std::string              cur;
    for (char c : s) {
        if (c == '+') {
            parts.push_back(std::string(trim(cur)));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    parts.push_back(std::string(trim(cur)));

    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        auto const& m = parts[i];
        if (m == "ctrl" || m == "control") key.ctrl = true;
        else if (m == "shift") key.shift = true;
        else if (m == "alt") key.alt = true;
        else return Hotkey{0, false, false, false, false};
    }

    std::string const& k  = parts.back();
    int                vk = 0;
    if (k.size() == 1 && k[0] >= 'a' && k[0] <= 'z') vk = 'A' + (k[0] - 'a');
    else if (k.size() == 1 && k[0] >= '0' && k[0] <= '9') vk = k[0];
    else if (k.size() >= 2 && k.size() <= 3 && k[0] == 'f') {
        int n = 0;
        for (size_t i = 1; i < k.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(k[i]))) { n = -1; break; }
            n = n * 10 + (k[i] - '0');
        }
        if (n >= 1 && n <= 24) vk = 0x70 + (n - 1); // VK_F1..VK_F24
    } else if (k == "insert" || k == "ins") vk = 0x2D;
    else if (k == "delete" || k == "del") vk = 0x2E;
    else if (k == "home") vk = 0x24;
    else if (k == "end") vk = 0x23;
    else if (k == "pageup") vk = 0x21;
    else if (k == "pagedown") vk = 0x22;
    else if (k == "pause") vk = 0x13;
    else if (k == "scrolllock") vk = 0x91;

    if (vk == 0) return Hotkey{0, false, false, false, false};
    key.vk = vk;
    return key;
}

} // namespace mblur
