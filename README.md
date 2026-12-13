# Mirrorborn VR

This repository is a fork of [Zoldyg-1/Mirrorborn](https://github.com/Zoldyg-1/Mirrorborn), intended to add Skyrim VR support to the original Mirrorborn mod. The DLL supports Skyrim AE 1.6.1170 and includes experimental copy/revert for Skyrim VR.

**Original mod:** [Mirrorborn - Copy NPC Appearance to the Player](https://www.nexusmods.com/skyrimspecialedition/mods/188509)

## Requirements

- Skyrim SE/AE 1.6.1170
- SKSE64 2.2.6
- Address Library for SKSE Plugins
- RaceMenu 0.4.20+

### Skyrim VR development test

Use Skyrim VR 1.4.15, SKSEVR 2.0.12, VR Address Library
(`Data/SKSE/Plugins/version-1-4-15-0.csv`), and SkyUI VR. Install the entire
`dist` bundle as a mod and enable `MirrorbornMCM.esp` after
`SkyUI_SE.esp`. Remove or disable any older copy of `Mirrorborn.dll`, including
copies in MO2's Overwrite folder.

Open **Mod Configuration → Mirrorborn**. Pick a nearby character to copy, or
choose **Revert appearance** if a copy is active. Incompatible characters are
listed below compatible ones and cannot be selected. Close the menu to apply
the action. A successful copy shows a HUD notification with the donor's name;
check `Mirrorborn.log` for details.

Run `just dist` to build the complete bundle in `dist`. Packaging requires
Node.js, Caprica, and Papyrus imports for SkyUI VR and Skyrim. The recipe defaults
to `build/caprica/Caprica.exe` and imports from `build/skyui`. To use other paths,
pass the compiler and a semicolon-separated list of import directories:

```powershell
just dist 'C:/Tools/Caprica.exe' 'C:/Papyrus/SkyUI-VR;C:/Papyrus/Skyrim'
```

For AE, use `just build` and install only `build/release/bin/Mirrorborn.dll`;
the MCM bundle is for VR.

Use a disposable save and revert before saving. VR does not write or
reapply Mirrorborn co-save records, change player scale, or copy skeleton
transforms. VR targeting and visual behavior still need in-game testing.
See the [VR validation notes](docs/skyrim-vr-validation.md).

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
