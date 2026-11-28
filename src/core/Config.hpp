// MotionBlur for LeviLamina (Minecraft Bedrock client) - settings.
// No LeviLamina dependency so it can be unit-tested standalone.

#pragma once

#include <algorithm>
#include <cmath>
#include <string>

namespace mblur {

struct ConfigData {
    int version = 1;

    bool        enabled   = true;
    std::string toggleKey = "none"; // e.g. "F10", "Ctrl+Shift+M"; "none" = unbound.
    bool        showToggleMessages = true;

    // Blur strength in percent: how much of the previous frame is kept at 60 FPS.
    // The per-frame weight is rescaled for other frame rates so the trail length stays the same.
    int strength = 50;

    // Only blur while playing (HUD visible). Menus, chat and inventories stay sharp.
    bool onlyWhilePlaying = true;
};

inline constexpr int kMaxStrength = 90;

inline int clampInt(int v, int lo, int hi) noexcept { return std::clamp(v, lo, hi); }

// Clamps every value into its valid range; returns true if anything changed.
inline bool sanitize(ConfigData& c) {
    ConfigData const before = c;
    c.strength = clampInt(c.strength, 0, kMaxStrength);
    if (c.toggleKey.empty()) c.toggleKey = "none";
    return before.strength != c.strength || before.toggleKey != c.toggleKey;
}

// Weight of the accumulated history for a frame that took `frameSeconds`.
// strength/100 is the weight at 60 FPS; w = s^(60*dt) keeps the decay per second constant.
inline float historyWeight(int strengthPercent, double frameSeconds) noexcept {
    double const s = clampInt(strengthPercent, 0, kMaxStrength) / 100.0;
    if (s <= 0.0) return 0.0f;
    double const dt = std::clamp(frameSeconds, 1.0 / 1000.0, 0.1);
    return static_cast<float>(std::pow(s, 60.0 * dt));
}

} // namespace mblur
