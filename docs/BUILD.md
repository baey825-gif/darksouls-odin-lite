# Building

[한국어](BUILD.ko.md)

Written for Ubuntu 26.04, including WSL on Windows. Older Ubuntu releases may not have `clang-21` in their package list.

## What you need

- The PC game folder: the one with `DARKSOULS.exe`, `dvdbnd0.bdt` to `dvdbnd3.bdt` and the `.bhd5` files
- The official [`Bonfire-v0.6.2.apk`](https://github.com/dfdx047/Bonfire/releases/tag/v0.6.2). Exactly this version
- JDK 17, the Android SDK (platform 36) and NDK r28c (28.2.13676358)
- LLVM 21. Other versions have not been tested; change `LLVM_VER` in `config.env` to try one

```bash
sudo apt install git cmake ninja-build glslang-tools spirv-tools python3-capstone python3-numpy openjdk-17-jdk clang-21 llvm-21-dev
```

For the Android parts, download the "command line tools" from the [Android Studio page](https://developer.android.com/studio#command-line-tools-only), then:

```bash
sdkmanager --sdk_root="$HOME/Android/Sdk" "platform-tools" "platforms;android-36" "build-tools;35.0.0" "ndk;28.2.13676358"
```

## Steps

```bash
cp config.env.example config.env    # edit the paths
./build.sh all
```

`all` runs these in order. You can also call them one by one.

| Command | What it does |
|---|---|
| `./build.sh source` | Downloads Bonfire v0.6.2 and applies `patches/` and `overlay/`. Also gets the SDL 3.4.14 Java files |
| `./build.sh engine` | Takes the engine libraries out of the official APK |
| `./build.sh dxvk` | Downloads DXVK native 1.9.2b, patches and compiles it |
| `./build.sh fast` | Translates the functions from your executable and compiles them together with the sound player. About 3 minutes |
| `./build.sh app` | Builds the app: `app/build/outputs/apk/release/app-release.apk` |

`engine` also copies the stock graphics library, so when calling the steps by hand always run it before `dxvk`.

There is one optional step, `./build.sh korean`. It takes the official Korean text and fonts out of your game files and puts them in the app. Run it before `app`.

The `fast` step should report that all 589 of 589 functions were translated (the message is in Korean). A lower number means that your executable is a different version, or that its code section is packed or encrypted. You can skip `fast` in that case: the app then uses the original functions and has no sound.

## Installing

```bash
adb install -r app-release.apk
```

Start the app once and import your PC game folder.

The app is signed with the debug key of your PC. **Keep that key** (`~/.android/debug.keystore`). An APK signed with another key cannot be installed over the old one, and uninstalling the app deletes the game files and your saves.

## If you change the list of functions

`tools/recomp/private.txt` lists the functions whose stack frame is moved into registers. Only add functions that have been compared with the original. One address that had never been compared made the game close on startup.
