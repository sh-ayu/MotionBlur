// Thin wrapper around ll::memory::hook. LeviLamina's headers predeclare D3D12 types that clash
// with <d3d12.h>, so the renderer talks to the hook API only through this header.
#pragma once

namespace mblur::hooks {

// Returns true on success; *original receives the trampoline.
bool hook(void* target, void* detour, void** original);
bool unhook(void* target, void* detour);

} // namespace mblur::hooks
