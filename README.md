# Dark Souls (PC) on the AYN Odin Lite

**Dark Souls: Prepare to Die Edition running natively on a 4 GB Android handheld, with sound, at 32 to 58 fps.** No Windows emulator, no streaming.

[한국어](README.ko.md)

![Screenshots taken on the Odin Lite](docs/img/screens.jpg)

*Taken on the device. The game text is Korean because that is how I play; English is the default.*

This is a set of patches for [Bonfire](https://github.com/dfdx047/Bonfire) v0.6.2, which made the native port possible. Bonfire's PC version starts on the Odin Lite, but it is silent, slow in the heavy areas and shows blue sparkles on wet walls. These patches fix that.

## What you get

- **Sound.** v0.6.2 leaves the game's audio calls empty in the PC version. A small player for the game's own sound files fills them in.
- **Speed.** 589 of the busiest game functions are recompiled from x86 to ARM64. Demon Ruins went from 18.6 to 45 fps.
- **Correct lighting.** Blue sparkles on wet walls and overly dark rooms are gone.
- **Less memory.** About 1.7 GB instead of 2.3 GB, by converting textures to a format Mali GPUs can read.
- **Fewer crashes.** Script errors no longer close the game, and it survives screen off and app switching.
- **Rear buttons.** M1 switches between running and walking, M2 jumps. The run/walk popup is in Korean for now.

![Before and after the lighting fix](docs/img/before_after.jpg)

*Undead Asylum before and after the lighting fix. Same area, different camera angle.*

## Speed

Odin Lite, 1024x576 (the default), one spot per area, measured on 2026-12-29.

| Area | Original functions | These patches |
|---|---:|---:|
| Demon Ruins | 18.6 | **45.0** |
| Sen's Fortress | 40.2 | **47.2** |
| Anor Londo | 46.5 | **57.5** |
| Undead Burg | 35.8 | **44.3** |
| Darkroot Garden | 37.4 | **44.8** |
| Blighttown | 30.9 | **38.8** |
| Firelink Shrine | 35.9 | **41.4** |
| Kiln of the First Flame | 37 | 36.9 |
| Oolacile | 32.5 | 31.7 |

The Kiln and Oolacile are limited by the GPU, so faster CPU code does not help there. The left column has the other graphics fixes on and no sound; the right column is with sound.

## Will it run on my device?

| | |
|---|---|
| **Tested** | AYN Odin Lite only (Dimensity 900, Mali-G68 MC4, 4 GB RAM, Android 11) |
| **Likely** | Faster Mali devices. Not confirmed |
| **Unknown** | Snapdragon / Adreno. Never tried |
| **Probably not** | CPUs older than Cortex-A76, or Android 10 and older |

If you try another device, please [open an issue](../../issues) with the model and what happened, including when it works.

## How to install

There is no ready-made APK. The fast code is generated from your own `DARKSOULS.exe`, so everyone builds their own. It takes about 6 minutes on a 12-thread PC, not counting downloads. You need Linux or WSL on Windows, and your own copy of the PC game (Prepare to Die Edition, not Remastered).

```bash
git clone https://github.com/baey825-gif/darksouls-odin-lite.git
cd darksouls-odin-lite
cp config.env.example config.env    # put your paths in here
./build.sh all
adb install -r app-release.apk      # build.sh prints the full path
```

What to install first and what each step does: **[docs/BUILD.md](docs/BUILD.md)**. Stuck? Open an issue with the last lines of the output.

Please do not share the APK you build. It contains code made from your game executable.

## Known limits

- Magic and pyromancy have not been tested.
- The longest continuous session so far is about 9 minutes.
- Sound effects are confirmed. Music has not been compared with the original.
- My game executable has a different SHA-1 from the one Bonfire lists as supported. The listed one has not been tested with these patches.
- It only hooks into the engine from the official Bonfire v0.6.2 APK. With any other version the game runs with its original functions and without sound.

Keep a copy of your save file.

## If something looks wrong

Turn the recompiled functions off and see if it goes away. In `Android/data/com.odinlite.darksouls/files/user_data/ds1_pc/dxvk_cache/dxvk.conf`, change the first line to `# 직접` (exactly that text, it tells the app to leave the file alone), set `d3d9.fastGame = 0`, and restart the game. All settings are described in [docs/SETTINGS.md](docs/SETTINGS.md) (Korean).

## How it works

1. `tools/recomp/recomp.py` translates 589 functions from your executable to C.
2. For 312 of them, `fast/privopt.cpp` (an LLVM tool) moves the function's stack frame out of game memory and into CPU registers.
3. `fast/host.c` puts the results in front of the originals at run time. The originals stay in place.
4. The results were compared with the original functions, on a PC and on the device. Functions that gave a different result are left out.

The full list of changes is in [CHANGES.md](CHANGES.md) (Korean).

## Credits

[Bonfire](https://github.com/dfdx047/Bonfire) by dfdx047 and contributors, and [DXVK](https://github.com/doitsujin/dxvk). See [NOTICE.md](NOTICE.md). The code here was written with Claude Code and tested on a real Odin Lite. License: GPL-3.0. Not affiliated with the game's publisher or with Bonfire.
