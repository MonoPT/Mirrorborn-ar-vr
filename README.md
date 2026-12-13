# Mirrorborn VR

This repository is a fork of [Zoldyg-1/Mirrorborn](https://github.com/Zoldyg-1/Mirrorborn), intended to add Skyrim VR support to the original Mirrorborn mod. VR support is a work in progress and is not yet available; this fork currently targets Skyrim SE/AE.

**Original mod:** [Mirrorborn - Copy NPC Appearance to the Player](https://www.nexusmods.com/skyrimspecialedition/mods/188509)

## Requirements

- Skyrim SE/AE 1.6.1170
- SKSE64 2.2.6
- Address Library for SKSE Plugins
- RaceMenu 0.4.20+

Skyrim VR is not supported yet. The appearance hooks currently use verified
Skyrim AE 1.6.1170 call-site offsets and instruction bytes; those cannot be
assumed to match Skyrim VR.

## Building

```powershell
just build
```

The `justfile` also provides `just configure`, `just format`,
`just format-check`, and `just clean`. Building requires Visual Studio 2022,
`just`, xmake 3.0.0+, and CommonLibSSE-NG at `lib/commonlibsse-ng`.

Output:

```text
build/release/bin/Mirrorborn.dll
```

## Credits

- SKSE Team
- CommonLibSSE-NG contributors
- meh321 - Address Library for SKSE Plugins
- expired6978 - RaceMenu
