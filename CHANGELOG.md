# Changelog

## [1.0.1] - 2026-11-29

### Fixed
- Resizing the window while the GPU is still busy no longer turns motion blur off for the rest of the session; the resize is retried on the next frame.

## [1.0.0] - 2026-11-28

First public release for Minecraft: Bedrock Edition 1.26.60 / LeviLamina client 26.60.x.

### Added
- Frame-rate independent motion blur on Direct3D 12: each frame is blended with the previous one at Present time, with the weight rescaled by frame time.
- The HUD and other still content stay sharp; menus, chat and inventories are not blurred by default (`onlyWhilePlaying`).
- `config.json` settings (`enabled`, `strength`, `onlyWhilePlaying`, `toggleKey`, `showToggleMessages`) that reload automatically, plus ModMenuBE support (English and Japanese).
- Client-side commands `/mblur` and `/motionblur`: `status`, `on`, `off`, `toggle`, `strength <0-90>`, `reload`, `help`.
