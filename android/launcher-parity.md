# Android launcher parity inventory

Baseline: GT3 PC Enhanced 1.0.3. The upstream [launcher option table](../src/launcher/ui.cpp), [control editor](../src/launcher/controls.cpp), [settings contracts](../src/platform/settings.h), and [input profile schema](../src/platform/input_map.h) define the comparison. **Direct** preserves the upstream meaning and settings; **Android equivalent** uses Android-specific APIs for the same task; **Not applicable** identifies a desktop-only feature. See the limits below for partial equivalents.

## Play and management

| Upstream feature | Classification and Android behavior |
| --- | --- |
| Add/play/remove discs, last played, region identification, unavailable-disc state | **Android equivalent**. Reads ISO or CHD directly through persistent document grants. The library retains unavailable entries and lets you relink them. |
| Install/extract game files, switch between installed data and direct play | **Not applicable** as a prerequisite for play: Android reads the disc image in place. Editable overrides and imports are separate workflows. |
| Play time | **Direct**. Count time in the runtime, not time spent in launcher settings. |
| Save manager | **Android equivalent**. Two virtual card slots; assign named folders, show capacity and per-save metadata/icons, create/rename/clear/delete folders, copy/delete individual saves, and import/export using the file picker. |
| Mod manager | **Android equivalent**. Import data-layout folders, show metadata, enable/reorder/remove, export a template; the Android host reader must apply precedence to both existing and new files. |
| Texture manager | **Android equivalent**. Import packs, show metadata, enable/reorder/remove, expose texture dumps; the GLES backend must actually hash and use replacements and support the applicable caching/dump options. |
| Song manager | **Android equivalent**. Per-disc race playlist and event slots, original/silence/custom tracks, title/artist edits, ordering, and WAV/MP3 file or recursive folder import. Imports are copied into the app's private storage and played through the game audio mixer; changes apply on the next launch of that disc. |
| Windows engine picker, per-engine EXEs, Explorer integration, Exit button | **Not applicable** in a single packaged Android engine. File operations use Android document providers; Back exits the launcher. |

## Display and graphics

| Upstream settings | Classification and Android behavior |
| --- | --- |
| Display mode, window location and size, fullscreen resolution | **Android equivalent**: use the device's fullscreen surface without a resolution picker; no Win32 window placement. |
| Refresh rate | **Android equivalent**: choose from refresh rates the device supports at its current resolution, with an automatic/system default. Android may arbitrate mode requests. |
| Vertical sync | **Android equivalent**: EGL synchronization where the driver supports it. Windows-only multi-interval or queue specifics are not assumed. |
| Frame cap, Game clock sync, Menu aspect, Movie aspect | **Direct**: custom FPS/frame time or Off; display-synced variable clock or static NTSC; menu Original/16:9/Stretch and movie Original/Stretch. Keep the frame cap independent of game tick rate. |
| Multi-Monitor and split screen second monitor | **Not applicable** to the single-surface renderer. Horizontal and vertical split screen on that surface remain in scope. |
| Resolution scale | **Direct**: 10–400%, 5% steps, default 100% of the displayed picture. Keep aspect ratio and show render pixel dimensions; do not change the surface size to simulate it. |
| Anti-aliasing and anisotropic filtering | **Android equivalent**: Off/FXAA and shader anisotropic filtering (Off/2×/4×/8×/16×). MSAA and AGSS require per-sample GS color and depth access that this renderer does not provide. |
| Levels of detail; road reflection/detail resolution; car reflections; environment-map detail; replay depth of field; render distance; smoke opacity | **Direct** settings and ranges, using the shared game effects and the GLES renderer. |
| Menu wheels; Race wheels from; Menu tires; Rear view: bumper and chase cameras | **Direct**. |

## Audio, Game, and Debug

| Upstream settings | Classification and Android behavior |
| --- | --- |
| Menu/Race/Replay music and Menu/Race/Replay sound effects | **Direct**. Six separate levels. |
| Audio output, Audio buffer | **Android equivalent**: use the Android audio backend, with its real configurable buffer period. WASAPI/kernel streaming are **not applicable**. |
| Game > General | **Direct**: Game and Interface language, speed/power/torque units, Starting credits including custom amount, horizontal/vertical split screen. Game language options follow the selected disc. |
| Game > HUD | **Direct**: Split and Single player HUD, Race HUD max width, HUD safe zone, Replay logo, all 21 colors defined in [`hud_colors.h`](../src/platform/hud_colors.h), with restore-default actions. |
| Game > Cameras | **Direct**: field of view, replay field of view, extra replay cameras, chase camera angle, cockpit camera and cockpit FOV. |
| Game > Extras | **Direct**: course scale X/Y/Z; prize car/course randomizers; unrestricted wheels; buy cars not for sale; new cars without assists; cars in a race 6–32 with separate override; rev cut; shift behavior with clutch and conditional H-shifter; tire wear, power and grip for both player and opponents. |
| Game > Surfaces | **Direct**: grip and rolling resistance for each of Tarmac, Kerbs, Grass, Sand, Gravel, Dirt, SF, WD, HT, Wet tarmac, Wet kerbs and Wet HT, including individual defaults. |
| Game > Challenges | **Direct**: Money decay, Car decay, Course shrinkage. |
| Debug: File log, Physics threads, Fill garage, Fill money, Unlock arcade tracks, Unlock all licenses, Menu race model, Race model level of detail | **Direct** where the runtime consumes them. Verify save-affecting controls on disposable test data. |
| Debug console and D3D sync logging | **Android equivalent**: Android log export, frame/renderer diagnostics where supported. An actual D3D log is **not applicable**. |

## Controls

| Upstream controls and workflows | Classification and Android behavior |
| --- | --- |
| Controller 1/2; Wheel 1/2; H-Shifter 1/2 | **Android equivalent**: share the upstream virtual control and binding model over Android input devices, with separate touch controls and automatic touch/controller switching. |
| Debug camera, keyboard/mouse bindings and hotkeys | **Partial equivalent**: gamepad and keyboard debug camera controls work with a fixed layout. There is no debug camera profile editor, mouse binding, or launcher hotkey editor. Supported gameplay bindings can be captured from a controller or keyboard. |
| Stick, trigger, steering, pedal and clutch dead zones; calibration/live monitor; controller vs wheel preference; steering filter, curve and graph | **Direct** semantics and settings where possible; use Android ranges and input events for detection and calibration. |
| Force feedback enable/strength/limits, inversion, tests and loss workaround | **Not supported**: the Android backend receives wheel input but does not send steering forces to wheels. |

## Android-specific limits

- Some EGL configurations enforce VSync even when the launcher requests Off. Android does not expose the PC swap-interval choices of two or three frames. A refresh-rate request never selects a display mode with a different physical resolution, and the OS may decline it.
- FXAA is available. MSAA and AGSS are not exposed: the GLES 3.0 backend has no per-sample destination color/depth path for the game's GS blending and depth tests.
- Texture packs support normal replacement, pre-caching, and bulk PNG dump/export. BC7 needs GLES BPTC support. Desktop BC compression of imported PNG/JPEGs and interactive per-texture dumping are not exposed.
- Android exposes ordinary controller and wheel input separately from steering-force output. Steering force feedback needs a device-specific output transport; generic device vibration is not a substitute.
- Android 7 can copy and export save data and timestamps, but its Java filesystem API cannot preserve PS2 extended file attributes.

## Acceptance

Run touch and controller flows on the emulator, and hardware-only tests on appropriate devices. For resolution, keep the output fixed at 1920×1080 and select 50% and 100% in the launcher. Verify 960×540 and 1920×1080 actual race render targets, app restart persistence, and an in-race screenshot at 100%. For race cars and frame cap, verify an actual grid and measured pacing, not just INI contents. Build ARM64 and ARMv7; publish only signed non-debug APKs with the upstream version and Android iteration.
