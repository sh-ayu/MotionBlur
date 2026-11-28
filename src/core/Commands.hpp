// MotionBlur for LeviLamina - client command and hotkey parsing (no LeviLamina dependency).

#pragma once

#include <string>
#include <string_view>

namespace mblur {

enum class CommandKind {
    NotOurs,
    Status,
    On,
    Off,
    Toggle,
    Reload,
    Strength,
    Help,
    Invalid,
};

struct ParsedCommand {
    CommandKind kind = CommandKind::NotOurs;
    std::string error;
    int         value = 0; // Strength percent for CommandKind::Strength.
};

// Accepts "/motionblur ...", "/mblur ...", and the same with a leading '.' (chat).
ParsedCommand parseCommand(std::string_view text);

struct Hotkey {
    int  vk    = 0; // Windows virtual-key code; 0 = unbound.
    bool ctrl  = false;
    bool shift = false;
    bool alt   = false;
    bool valid = true; // false when the text could not be parsed.
};

// "none" / "" -> unbound. Otherwise modifiers joined by '+': "Ctrl+Shift+F12", "Alt+M", "F10".
Hotkey parseHotkey(std::string_view text);

} // namespace mblur
