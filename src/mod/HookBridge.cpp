#include "mod/HookBridge.hpp"

#include <ll/api/memory/Hook.h>

namespace mblur::hooks {

bool hook(void* target, void* detour, void** original) {
    return ll::memory::hook(target, detour, original, ll::memory::HookPriority::Normal) == 0;
}

bool unhook(void* target, void* detour) { return ll::memory::unhook(target, detour); }

} // namespace mblur::hooks
