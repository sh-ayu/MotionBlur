#include "core/Commands.hpp"
#include "core/Config.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace mblur;

void check(bool condition, char const* description) {
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        std::exit(1);
    }
}

bool near(double a, double b) { return std::abs(a - b) < 1e-4; }

int main() {
    check(near(historyWeight(50, 1.0 / 60.0), 0.5), "Strength is the weight at 60 FPS");
    check(near(historyWeight(50, 1.0 / 120.0), std::sqrt(0.5)), "120 FPS keeps more of each frame");
    check(near(std::pow(historyWeight(50, 1.0 / 144.0), 144.0), std::pow(0.5, 60.0)), "Decay per second is constant");
    check(historyWeight(0, 1.0 / 60.0) == 0.0f, "Zero strength disables blending");
    check(historyWeight(200, 1.0 / 60.0) <= 0.9f + 1e-6f, "Strength is capped at 90%");
    check(historyWeight(50, 10.0) > 0.0f, "Long frames are clamped instead of decaying to zero instantly");

    ConfigData config;
    config.strength  = 150;
    config.toggleKey = "";
    check(sanitize(config) && config.strength == 90 && config.toggleKey == "none", "Out-of-range values are clamped");
    check(!sanitize(config), "Valid settings are left alone");

    check(parseCommand("/mblur").kind == CommandKind::Status, "Bare command shows status");
    check(parseCommand(".MotionBlur toggle").kind == CommandKind::Toggle, "Alias, dot prefix and case");
    auto strength = parseCommand("/mblur strength 35");
    check(strength.kind == CommandKind::Strength && strength.value == 35, "Strength command");
    check(parseCommand("/mblur strength 91").kind == CommandKind::Invalid, "Strength above 90 is rejected");
    check(parseCommand("/mblur strength -1").kind == CommandKind::Invalid, "Negative strength is rejected");
    check(parseCommand("/mblur strength").kind == CommandKind::Invalid, "Strength needs a value");
    check(parseCommand("/mblur on now").kind == CommandKind::Invalid, "Extra arguments are rejected");
    check(parseCommand("/say mblur").kind == CommandKind::NotOurs, "Other commands are untouched");

    auto hotkey = parseHotkey("Ctrl+Shift+M");
    check(hotkey.valid && hotkey.ctrl && hotkey.shift && !hotkey.alt && hotkey.vk == 'M', "Modifier hotkey");
    check(parseHotkey("F10").vk == 0x79, "Function key");
    check(!parseHotkey("Hyper+M").valid, "Unknown modifier is rejected");
    std::cout << "All MotionBlur core tests passed\n";
}
