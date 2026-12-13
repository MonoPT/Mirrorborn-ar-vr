# Mirrorborn

**Nexus Mods:** [Mirrorborn - Copy NPC Appearance to the Player](https://www.nexusmods.com/skyrimspecialedition/mods/188509)

## Requirements

- Skyrim SE/AE 1.6.1170
- SKSE64 2.2.6
- Address Library for SKSE Plugins
- RaceMenu 0.4.20+

## Building

Requires Visual Studio 2022, xmake 3.0.0+, and CommonLibSSE-NG at `lib/commonlibsse-ng`.

```powershell
xmake f -m release --toolchain=msvc --skyrim_se=n --skyrim_ae=y --skyrim_vr=n --tests=n --rex_ini=n --rex_json=n --rex_toml=n --skse_xbyak=n --yes
xmake build Mirrorborn
```

Output:

```text
build/release/bin/Mirrorborn.dll
```

## Credits

- SKSE Team
- CommonLibSSE-NG contributors
- meh321 - Address Library for SKSE Plugins
- expired6978 - RaceMenu
- [MonoPT](https://github.com/MonoPT) - Skyrim VR support and Mirrorborn MCM

## AE and VR support in this fork

This fork keeps the original AE console commands and adds Skyrim VR support and a **Mirrorborn MCM** for both editions.

| Edition | Requirements for the MCM | Name search input |
| --- | --- | --- |
| **Skyrim AE 1.6.1170** | SKSE64 2.2.6, Address Library for SKSE Plugins, and SkyUI | Standard SkyUI text box |
| **Skyrim VR 1.4.15** | SKSEVR 2.0.12, VR Address Library for SKSEVR, and SkyUI VR | [VR Keyboard](https://www.nexusmods.com/skyrimspecialedition/mods/64319), required for name search only |

Install the full `dist` bundle as one mod and enable `MirrorbornMCM.esp` after `SkyUI_SE.esp`. RaceMenu is needed only for the original AE `skee` console commands, not for the MCM.

Open **Mod Configuration → Mirrorborn** to copy a nearby NPC or search by name across your enabled plugins. Incompatible characters are disabled. **Recent presets** keeps your last ten distinct copies, and **Revert appearance** is available while a copy is active. Close the menu to apply your selection. Active copies are restored on save load. If you use VRIK, you may need to recalibrate after copying or reverting.

The build command above is for the original project. In this branch, use `just build` for the shared DLL or `just dist` for the full AE/VR bundle. Packaging requires Node.js, Caprica, and Papyrus imports for Skyrim, SkyUI, and VR Keyboard.
