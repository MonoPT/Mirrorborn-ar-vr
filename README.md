# Mirrorborn AE/VR

Copy an NPC’s appearance onto your character in **Skyrim AE or VR**, then switch back whenever you like. This fork of [Mirrorborn](https://github.com/Zoldyg-1/Mirrorborn) adds experimental VR support and a **SkyUI Mod Configuration Menu (MCM)** for both editions, while keeping the original AE console commands.

## What’s in the MCM

- **Nearby characters:** Browse loaded NPCs near you by name. Compatible characters appear first; incompatible ones are greyed out at the bottom.
- **Search all NPCs by name:** Find someone even if they’re in another part of Skyrim. Search includes NPCs added by your enabled mods. Compatible results show their source plugin so you can tell same-name entries apart.
- **Recent presets:** The menu remembers your last 10 distinct successful copies for each save. Copying the same NPC again moves them to the top without adding a duplicate.
- **Revert appearance:** Restore your original look. This option only appears while a copy is active.

## Optional: OBody NG (AE and VR)

Mirrorborn automatically uses [OBody NG](https://github.com/Aietos/OBody-NG) when its SKSE plugin API v1 is available and ready. No OBody installation or configuration is required.

Copying a nearby NPC also copies their assigned preset to the player. Search and Recent presets need a single matching high-process actor. If no preset can be identified, the player's current preset stays in place. Changing your own preset in OBody while copied does not change the NPC. OBody saves your current selection; **Revert appearance** restores the assignment you had before the first copy, including no assignment.

**Skyrim VR:** With OBody and RaceMenu BodyMorph API v4, Mirrorborn also hooks RaceMenu's `ApplyBodyMorphs` interface. OBody mesh updates requested with deferred skin updates inside the locked SKSEVR task dispatcher run after the lock is released. This covers only player updates, including those outside a copy. NPC updates are unchanged. It does not change preset assignments or disable parallel morphing. Look for `VR OBody: post-dispatch morph bridge enabled` in `Mirrorborn.log`. Other callers and unlocked updates pass through unchanged.

## Install on Skyrim VR

**Requirements**

- Skyrim VR **1.4.15** and **SKSEVR 2.0.12**
- **VR Address Library for SKSEVR**
- **SkyUI VR** and its requirements
- [**VR Keyboard**](https://www.nexusmods.com/skyrimspecialedition/mods/64319) — required for **Search by name** only. Nearby characters and Recent presets work without it.

RaceMenu is not required on VR. When `skeevr.dll` is loaded, Mirrorborn automatically defers copy, revert and load reapply until SKSEVR releases its task-queue lock. This experimental workaround targets a freeze with parallel morphing. Mirrorborn requests keep their order, but other plugins' queued tasks can now finish before the rebuild, especially when loading a save.

The workaround checks the VR runtime and both dispatch paths before redirecting SkyrimVR.exe's `ReleaseSemaphore` import in memory. It does not patch SKSEVR or change RaceMenu settings. If verification fails, Mirrorborn logs the failure and skips the affected operation rather than rebuilding under the lock. Look for `RaceMenu post-dispatch workaround enabled` and `running post-dispatch` in `Mirrorborn.log`.

1. Install the entire bundle (`dist` if you built it yourself) as one mod in your mod manager.
2. Enable `MirrorbornMCM.esp` and load it after `SkyUI_SE.esp`.
3. If you’re upgrading, remove or disable older copies of `Mirrorborn.dll`, including any copy in Mod Organizer 2’s **Overwrite** folder.

## Use the MCM

Load your save and open **Mod Configuration → Mirrorborn**. Pick a nearby character, open **Recent presets**, or choose **Search all NPCs by name**. For a search, select **Search by name**, type at least two characters, and confirm. AE opens a regular SkyUI text box; VR opens VR Keyboard. Select a match, then **close the menu to apply the copy**. A HUD notification tells you who was copied.

To restore your character, choose **Revert appearance** and close the menu again.

### What gets copied?

Mirrorborn copies the NPC’s appearance, not their outfit. **Nearby characters** uses the live NPC as the donor. **Search by name** and **Recent presets** use the NPC’s base record from your load order, so they don’t include changes applied only to the live NPC. Donors must have a supported humanoid setup and match your character’s sex; child races aren’t supported.

An active copy and your recent presets are saved in the SKSE co-save. Loading that save reapplies the copy, and **Revert appearance** still restores your original look. If the donor is no longer available, Mirrorborn skips the restore and logs why. Earlier VR builds that only saved recent presets cannot recover an active copy they never saved.

VR uses the same appearance rebuild as AE, including donor scale, skeleton transforms, and armor attachment. Reverting restores your original scale and weight and rebuilds your original model. If you use **VRIK**, you may need to recalibrate after copying or reverting, especially when the donor is a different height.

VR support is still experimental. Use a test save when trying a new build, and check `Mirrorborn.log` in your SKSEVR logs folder if a copy fails.

## Skyrim AE

For Skyrim AE **1.6.1170**, use **SKSE64 2.2.6** and **Address Library for SKSE Plugins**. For the MCM, install **SkyUI** and the full `dist` bundle, then enable `MirrorbornMCM.esp` after `SkyUI_SE.esp`. You don’t need VR Keyboard on AE.

If you prefer the original console commands, use **RaceMenu 0.4.20+**. Select an NPC and use `skee copy`, then use `skee revert` to restore your appearance or `skee status` to check the current state. For a console-only install, you only need `Mirrorborn.dll` under `Data/SKSE/Plugins`.

## Build from source

- `just build` builds the DLL at `build/release/bin/Mirrorborn.dll`. Requires Visual Studio 2022, `just`, and xmake 3.0.0 or later.
- `just dist` builds the complete AE/VR bundle in `dist`. It also requires Node.js, Caprica, and Papyrus imports for SkyUI (including its text-input API), Skyrim, and VR Keyboard. The default paths are `build/caprica/Caprica.exe` and `build/papyrus-imports`. You can set `MIRRORBORN_CAPRICA` and `MIRRORBORN_PAPYRUS_IMPORTS` in the local, ignored `build/dist.env` file.

To use a different compiler or import directory, pass the compiler path followed by a semicolon-separated list of import directories:

```powershell
just dist 'C:/Tools/Caprica.exe' 'C:/Papyrus/SkyUI-VR;C:/Papyrus/Skyrim;C:/Papyrus/VRKeyboard'
```


## Credits

- [Zoldyg-1](https://github.com/Zoldyg-1) — [original Mirrorborn mod](https://www.nexusmods.com/skyrimspecialedition/mods/188509)
- The SKSE, CommonLibSSE-NG, and SkyUI VR contributors
- meh321 and the VR Address Library contributors
- expired6978 — RaceMenu
