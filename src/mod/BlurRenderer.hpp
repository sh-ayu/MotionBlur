// MotionBlur - D3D12 frame accumulation at Present time.

#pragma once

#include <functional>
#include <string>

namespace mblur::gfx {

using LogFn = std::function<void(bool error, std::string const& message)>;

// Hooks IDXGISwapChain::Present/Present1 and ID3D12CommandQueue::ExecuteCommandLists.
// Returns false (and logs why) when the hooks could not be installed.
bool install(LogFn log);

// Removes the hooks, waits for threads still inside them, and releases every GPU object.
// Safe to call when install() failed.
void uninstall();

// Read by the render thread on every Present.
// active:   blur this frame (enabled, and playing when onlyWhilePlaying is set).
// strength: percent of the previous frame kept at 60 FPS (0-90).
void setState(bool active, int strength);

// Empty while blur can run; otherwise a short reason (hooks failed, Direct3D 11, device lost...).
std::string unavailableReason();

} // namespace mblur::gfx
