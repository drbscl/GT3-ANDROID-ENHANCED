# GT3 Android Enhanced

A native Android port of Gran Turismo 3: A-Spec based on [GT3 PC Enhanced](https://github.com/Silentwarior112/GT3-PC-ENHANCED) and the [Gran Turismo 3 decompilation](https://github.com/Silentwarior112/gt3-decomp). It runs the ported game directly, not a PS2 emulator. No game files are bundled.

## Install and play

1. On a device with **Android 7.0 or later**, download a signed APK from the [release page](https://github.com/drbscl/GT3-ANDROID-ENHANCED/releases). Choose **`app-arm64-v8a-release.apk`** for most phones, tablets, and handhelds. Use `app-armeabi-v7a-release.apk` only if your device needs a 32-bit ARM build.
2. Open the APK to install it. If Android blocks the install, allow installs from the app that opened the APK (for example, your browser or file manager).
3. Copy your own Gran Turismo 3 **ISO or CHD** to local storage, such as **Downloads**. Open **GT3 Android Enhanced**, tap **Choose ISO or CHD**, and wait for indexing. The app reads the image in place; leave it where you selected it. **Disc library** keeps previously selected images available.
4. Leave **Game language** on Automatic to use the disc default, or pick one of the available languages. Enable **Skip intro movie** if you want, then tap **Play**. Release `v1.0.3.1` and earlier support ISO only and use older launcher labels.

Use the on-screen controls or pair a controller in Android settings. Controller input hides the touch controls in-game; tapping the screen shows them again. You can also navigate the launcher with the D-pad and the controller's south button.

**Preview status:** The European PAL v2.00 ISO booted and entered a race on the ARM64 emulator, but racing there was slow. The upstream port also supports the North American (NTSC-U) and Japanese (NTSC-J) releases; on Android those regions have only been checked with synthetic discs for region detection and asset lookup, not gameplay. The ARMv7 build has not been play-tested.

## Launcher and settings

Open **Settings** for display, graphics, race size, audio, gameplay, and controller options. Android uses the device's fullscreen output at all times. **Display → Resolution Scale** changes the internal render size and defaults to **100%** of the game picture. Reduce it to trade picture detail for performance. Settings apply the next time you start the game.

The launcher also manages virtual memory cards, mods, texture packs, and per-disc soundtracks. See the [launcher parity inventory](android/launcher-parity.md) for Android equivalents and platform limits.

| Launcher with an indexed ISO | Display settings |
| --- | --- |
| ![Android launcher showing the selected disc, settings, and Play](android/screenshots/launcher.png) | ![Display settings showing 100% internal resolution scale on a 1080p display](android/screenshots/launcher-settings.png) |

## Updates and building from source

For updates through [Obtainium](https://obtainium.imranr.dev/), add `https://github.com/drbscl/GT3-ANDROID-ENHANCED` as a GitHub source. Turn on **Include pre-releases** to receive previews, and enable CPU architecture filtering to keep the right APK for your device.

Release numbers use the upstream version plus an Android iteration: `1.0.3.1` is Android iteration 1 on GT3 PC Enhanced `1.0.3`.

See the [Android developer guide](android/README.md) for building from source, APK filters, and release instructions. Upstream PC setup and features are documented in the [GT3 PC Enhanced repository](https://github.com/Silentwarior112/GT3-PC-ENHANCED).

Thanks to @MisukaM and @Hatersbby for upstream testing.

## AI usage

The Android port used OpenAI's **GPT-6.2 Sol** (`gpt-6.2-sol`) through omp. The main agent and its subagents helped implement the Android launcher and touch/controller support, debug native game boot in the Android emulator, and automate APK builds and releases. This disclosure covers the Android fork's development, not the original GT3 decompilation or upstream PC port. The app does not use an AI model at runtime.

The omp session for this work logged the following usage, including all 14 subagents and excluding the turn that generated the cost report:

| Scope | Model calls | API-equivalent cost (USD) |
|---|---:|---:|
| Main agent | 1,693 | $52.71 |
| 14 subagents | 487 | $10.49 |
| **Total** | **2,180** | **$63.20** |

The session logged 6,182,474 uncached input tokens, 433,640,192 cached input tokens, and 747,137 output tokens. The estimate uses the rates recorded by omp: $2.00, $0.10, and $10.00 per million tokens, respectively. It is not an OpenAI invoice or a Codex credit deduction.
