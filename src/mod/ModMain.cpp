#include "core/Commands.hpp"
#include "core/Config.hpp"
#include "mod/BlurRenderer.hpp"

#include <ll/api/memory/Hook.h>
#include <ll/api/mod/RegisterHelper.h>
#include <ll/api/service/TargetedBedrock.h>
#include <mc/client/game/ClientInstance.h>
#include <mc/client/game/MinecraftGame.h>
#include <mc/client/gui/GuiData.h>
#include <mc/network/LoopbackPacketSender.h>
#include <mc/network/packet/CommandRequestPacket.h>
#include <mc/network/packet/TextPacket.h>
#include <nlohmann/json.hpp>

#include <windows.h>

#include <chrono>
#include <cmath>
#include <climits>
#include <filesystem>
#include <fstream>
#include <optional>
#include <utility>

namespace mblur {

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ConfigData, version, enabled, toggleKey, showToggleMessages, strength,
                                  onlyWhilePlaying)

namespace {
using namespace std::chrono_literals;
using Json  = nlohmann::json;
using Clock = std::chrono::steady_clock;

// Checks field types and rewrites numbers for integer fields as int. Settings editors (ModMenuBE
// sliders) may save 50 as 50.0, so finite floats are accepted and rounded.
void normalizeConfig(Json& value, Json const& defaults) {
    if (!value.is_object()) throw std::runtime_error("expected a JSON object");
    for (auto const& [key, field] : defaults.items()) {
        auto it = value.find(key);
        if (it == value.end()) continue;
        if (field.is_number_integer()) {
            double n = 0;
            if (it->is_number_unsigned()) n = static_cast<double>(it->get<Json::number_unsigned_t>());
            else if (it->is_number_integer()) n = static_cast<double>(it->get<Json::number_integer_t>());
            else if (it->is_number_float()) n = std::round(it->get<double>());
            else throw std::runtime_error("'" + key + "' must be a number");
            if (!std::isfinite(n) || n < INT_MIN || n > INT_MAX) {
                throw std::runtime_error("'" + key + "' must be a 32-bit integer");
            }
            *it = static_cast<int>(n);
        } else if (it->type() != field.type()) {
            throw std::runtime_error("'" + key + "' has the wrong type");
        }
    }
}

void sendLocalMessage(std::string const& message) {
    if (auto client = ll::service::getClientInstance()) {
        client->getGuiData()->displayClientMessage("[MotionBlur] " + message, std::nullopt, false);
    }
}

bool gameIsForeground() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool keyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool hotkeyDown(Hotkey const& key) {
    return key.valid && key.vk != 0 && keyDown(key.vk) && key.ctrl == keyDown(VK_CONTROL)
        && key.shift == keyDown(VK_SHIFT) && key.alt == keyDown(VK_MENU);
}

bool isPlaying() {
    auto client = ll::service::getClientInstance();
    if (!client || !client->getLocalPlayer()) return false;
    auto const screen = client->getTopScreenName();
    return screen == "hud_screen" || screen == "in_game_play_screen";
}

class Mod {
public:
    bool load();
    bool enable();
    bool disable();

    void afterUpdate();
    bool handlePacket(Packet const& packet);
    void logError(char const* action, std::exception const& error) const {
        mSelf->getLogger().error("{}: {}", action, error.what());
    }

private:
    bool        reload(bool force);
    bool        save();
    std::string saveStrength(int strength);
    bool effectiveEnabled() const { return mEnabledOverride.value_or(mConfig.enabled); }
    void publish(bool playing) const {
        gfx::setState(mRunning && effectiveEnabled() && (!mConfig.onlyWhilePlaying || playing), mConfig.strength);
    }

    std::shared_ptr<ll::mod::NativeMod> mSelf;
    std::filesystem::path               mConfigPath;
    std::optional<std::string>          mLastConfig;
    bool                                mLastConfigValid = false;
    ConfigData                          mConfig;
    std::optional<bool>                 mEnabledOverride;
    Hotkey                              mHotkey;
    bool                                mHotkeyWasDown = false;
    Clock::time_point                   mNextConfigCheck{};
    bool                                mRunning = false;
};

Mod mod;

LL_TYPE_INSTANCE_HOOK(FrameHook, ll::memory::HookPriority::Normal, MinecraftGame, &MinecraftGame::$update, void) {
    origin();
    try {
        mod.afterUpdate();
    } catch (std::exception const& error) {
        mod.logError("Frame update failed", error);
    }
}

LL_TYPE_INSTANCE_HOOK(CommandHook, ll::memory::HookPriority::Normal, LoopbackPacketSender,
                      &LoopbackPacketSender::$sendToServer, void, Packet& packet) {
    try {
        if (mod.handlePacket(packet)) return;
    } catch (std::exception const& error) {
        mod.logError("Command handling failed", error);
    }
    origin(packet);
}

bool Mod::load() {
    mSelf = ll::mod::NativeMod::current();
    if (!mSelf) return false;
    mConfigPath = mSelf->getConfigDir() / "config.json";
    if (!std::filesystem::exists(mConfigPath)) save();
    reload(true);
    return true;
}

bool Mod::save() {
    try {
        std::filesystem::create_directories(mConfigPath.parent_path());
        auto const text = Json(mConfig).dump(4) + '\n';
        std::ofstream out(mConfigPath, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << text;
        out.close();
        mLastConfig      = text;
        mLastConfigValid = true;
        return true;
    } catch (std::exception const& error) {
        mSelf->getLogger().warn("Unable to write config.json: {}", error.what());
        return false;
    }
}

// Updates only "strength" in config.json so other edits in the file are kept.
std::string Mod::saveStrength(int strength) {
    reload(false); // pick up edits saved in the last 500 ms
    if (!mLastConfigValid) {
        return "config.json has an error; fix it or run /mblur reload before changing the strength.";
    }
    try {
        Json file = Json::parse(mLastConfig.value_or("{}"));
        if (!file.is_object()) throw std::runtime_error("expected a JSON object");
        file["strength"] = strength;
        auto const text  = file.dump(4) + '\n';
        std::ofstream out(mConfigPath, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << text;
        out.close();
        mLastConfig      = text;
        mConfig.strength = strength;
        return fmt::format("Strength set to {}%.", strength);
    } catch (std::exception const& error) {
        mSelf->getLogger().warn("Unable to write config.json: {}", error.what());
        mConfig.strength = strength;
        return fmt::format("Strength set to {}% for this session (could not save config.json).", strength);
    }
}

bool Mod::reload(bool force) {
    try {
        std::ifstream in(mConfigPath, std::ios::binary);
        std::string   contents(64 * 1024 + 1, '\0');
        in.read(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!in.eof() || in.bad()) {
            if (force) mSelf->getLogger().warn("Unreadable config.json or file exceeds 64 KiB");
            return false;
        }
        contents.resize(static_cast<std::size_t>(in.gcount()));
        if (!force && mLastConfig == contents) return mLastConfigValid;
        mLastConfig      = contents;
        mLastConfigValid = false;

        Json defaults = ConfigData{};
        auto edited   = Json::parse(contents);
        normalizeConfig(edited, defaults);
        defaults.update(edited, true);
        auto config = defaults.get<ConfigData>();
        sanitize(config);
        auto hotkey = parseHotkey(config.toggleKey);
        if (!hotkey.valid) mSelf->getLogger().warn("Invalid toggleKey '{}'. The hotkey is unbound.", config.toggleKey);

        if (force || mConfig.enabled != config.enabled) mEnabledOverride.reset();
        mConfig          = std::move(config);
        mHotkey          = hotkey;
        mLastConfigValid = true;
        return true;
    } catch (std::exception const& error) {
        mSelf->getLogger().warn("Unable to reload config.json: {}", error.what());
        return false;
    }
}

bool Mod::enable() {
    auto self = mSelf;
    bool const blur = gfx::install([self](bool error, std::string const& message) {
        if (error) self->getLogger().warn("{}", message);
        else self->getLogger().info("{}", message);
    });
    if (!blur) mSelf->getLogger().error("Motion blur is unavailable; commands still respond");
    if (FrameHook::hook() != 0) {
        mSelf->getLogger().error("Could not install the MinecraftGame update hook");
        gfx::uninstall();
        return false;
    }
    if (CommandHook::hook() != 0) {
        mSelf->getLogger().error("Could not install the local command hook");
        FrameHook::unhook();
        gfx::uninstall();
        return false;
    }
    mRunning = true;
    mSelf->getLogger().info("MotionBlur enabled (strength {}%)", mConfig.strength);
    return true;
}

bool Mod::disable() {
    mRunning = false;
    gfx::setState(false, 0);
    bool const commands = CommandHook::unhook();
    bool const frames   = FrameHook::unhook();
    gfx::uninstall();
    return commands && frames;
}

void Mod::afterUpdate() {
    if (!mRunning) return;
    auto const now = Clock::now();
    if (now >= mNextConfigCheck) {
        mNextConfigCheck = now + 500ms;
        reload(false);
    }

    // Only react while playing so typing the key in chat, signs or text boxes does not toggle the blur.
    bool const playing = isPlaying();
    bool const down    = playing && gameIsForeground() && hotkeyDown(mHotkey);
    if (down && !mHotkeyWasDown) {
        mEnabledOverride = !effectiveEnabled();
        if (mConfig.showToggleMessages) sendLocalMessage(effectiveEnabled() ? "Enabled." : "Disabled.");
    }
    mHotkeyWasDown = down;

    publish(playing);
}

bool Mod::handlePacket(Packet const& packet) {
    ParsedCommand command;
    switch (packet.getId()) {
    case MinecraftPacketIds::CommandRequest:
        command = parseCommand(static_cast<CommandRequestPacket const&>(packet).mCommand.get());
        break;
    case MinecraftPacketIds::Text:
        command = std::visit([](auto const& body) { return parseCommand(body.mMessage.get()); },
                             static_cast<TextPacket const&>(packet).mBody.get());
        break;
    default:
        return false;
    }
    if (!mRunning || command.kind == CommandKind::NotOurs) return false;

    std::string message;
    switch (command.kind) {
    case CommandKind::NotOurs: return false;
    case CommandKind::Status: {
        auto const reason = gfx::unavailableReason();
        message = fmt::format("{} | strength {}% | {}", effectiveEnabled() ? "on" : "off", mConfig.strength,
                              mConfig.onlyWhilePlaying ? "only while playing" : "always");
        if (!reason.empty()) message += " | unavailable: " + reason;
        break;
    }
    case CommandKind::Toggle:
    case CommandKind::On:
    case CommandKind::Off: {
        mEnabledOverride = command.kind == CommandKind::Toggle ? !effectiveEnabled() : command.kind == CommandKind::On;
        auto const reason = gfx::unavailableReason();
        if (!reason.empty()) message = (effectiveEnabled() ? "Enabled, but blur is unavailable: " : "Disabled. Blur is unavailable: ") + reason;
        else if (mConfig.showToggleMessages) message = effectiveEnabled() ? "Enabled." : "Disabled.";
        break;
    }
    case CommandKind::Strength:
        message = saveStrength(command.value);
        break;
    case CommandKind::Reload:
        message = reload(true) ? "Config reloaded." : "Config reload failed. See the log.";
        break;
    case CommandKind::Help:
        message = "/mblur status | on | off | toggle | strength <0-90> | reload | help";
        break;
    case CommandKind::Invalid:
        message = command.error;
        break;
    }
    if (!message.empty()) sendLocalMessage(message);
    return true;
}

} // namespace
} // namespace mblur

LL_REGISTER_MOD(mblur::Mod, mblur::mod)
