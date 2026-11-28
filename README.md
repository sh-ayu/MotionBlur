# MotionBlur

[日本語版 README](README.ja.md)

Frame-rate independent motion blur for Minecraft Bedrock (Windows, LeviLamina client).

Each frame is blended with the previous one right before it is shown. Pixels that do not move
(the HUD while you look around, a still scene) stay sharp; only moving content leaves a trail.
The blend weight is rescaled by frame time, so the trail lasts as long at 240 FPS as it does at 60 FPS.

- Client only. No packets are sent, nothing in the world changes, works on any server.
- Direct3D 12 only (the default renderer on Windows). On Direct3D 11 the mod logs a warning and does nothing.
- Menus, chat and inventories stay sharp by default (`onlyWhilePlaying`).

## Install

Requires Minecraft Bedrock 1.26.60 and LeviLamina client 26.60.

```
lip install github.com/sh-ayu/MotionBlur
```

Or download `MotionBlur-client-windows-x64.zip` from the
[releases](https://github.com/sh-ayu/MotionBlur/releases) and extract the `MotionBlur` folder into your
instance's `mods` folder.

## Settings

`mods/MotionBlur/config/config.json` (reloaded automatically, or edit it from ModMenuBE):

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `true` | Turn the blur on or off |
| `strength` | `50` | Percent of the previous frame kept at 60 FPS (0-90). Higher = longer trails |
| `onlyWhilePlaying` | `true` | Only blur while the HUD is the top screen |
| `toggleKey` | `"none"` | Hotkey such as `F10` or `Ctrl+Shift+M` |
| `showToggleMessages` | `true` | Print a chat line when toggled |

## Commands

`/mblur` (or `/motionblur`): `status`, `on`, `off`, `toggle`, `strength <0-90>`, `reload`, `help`.
Commands are handled on your client and never reach the server.

## How it works

The mod hooks `IDXGISwapChain::Present`/`Present1` and `ID3D12CommandQueue::ExecuteCommandLists`.
At Present it copies the back buffer, draws `mix(current, history, w)` back into it
(in squared space for 8/10-bit swap chains, linear for FP16), and keeps the result as the next frame's history.
`w = (strength / 100) ^ (60 * frameSeconds)`.

## Building

```
xmake f -m release --vs=2026
xmake                          # mod -> bin/MotionBlur
xmake build motionblur_tests && xmake run motionblur_tests
xmake build motionblur_d3d12_smoke && xmake run motionblur_d3d12_smoke   # runs the blur pass on a test swap chain
```

## License

MIT. Inspired by the accumulation mode of Natural Motion Blur (Java Edition); no code or assets from it are used.
