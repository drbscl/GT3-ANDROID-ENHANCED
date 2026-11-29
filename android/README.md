# GT3 Enhanced on Android

The Android launcher opens user-selected GT3 ISO and CHD images through Android's system file picker and indexes `GT3.VOL` with the fork's native readers. The disc library retains document grants between restarts and lets you relink moved or unavailable images. The app reads the image in place, without extracting it or requesting broad storage access. Choose a local file if the document provider cannot seek. A D-pad and the controller's south button can operate the launcher.

After indexing a disc, **Game language** offers the languages present in its menu assets. Automatic uses the disc's default. The launcher saves the choice and passes it to the shared runtime language resolver. On the ARM64 emulator, the PAL ISO defaulted to English (UK); French was selectable by touch and D-pad/A and survived an app restart.

**Skip intro movie** is off by default and can be toggled by touch or D-pad/A. The launcher saves it and passes it to the native startup entry. It skips only the movie after the memory-card warning; attract-mode playback is unchanged.

Once indexing finishes, select **Play**. The launcher hands the disc image to the original game runtime; it does not launch the Windows executable or a PS2 emulator.

The in-game overlay follows [ARMSX2’s landscape touch layout](https://github.com/ARMSX2/ARMSX2/blob/master/platforms/android/app/src/main/java/com/armsx2/ui/touch/TouchControls.kt): stacked shoulders, a D-pad and face-button diamond, and both analog sticks. Face and shoulder presses follow your thumb as it slides between or across buttons. Stick-clicks and emulator-only controls are not shown. Using a controller hides the overlay; touching the screen or disconnecting the active controller restores it.

**Settings → Display** uses the device's fullscreen surface, with no output resolution picker. Resolution Scale ranges from 10% to 400% in 5% steps and defaults to 100% of the displayed game picture. A 16:9 race shown on a 1920×1080 surface renders at 1920×1080 at 100%, or 960×540 at 50%, within the device's GLES limits. The launcher shows an estimate; the game log records actual race buffer and output sizes. Frame cap, VSync, same-resolution refresh requests, the game clock, and menu and movie aspect ratios are separate controls.

**Settings → Race** sets the total grid size for eligible races (6–32 cars). Enable **Override Smaller Grids** to affect events that normally have two to five cars. Solo events are unchanged. For other settings and manager workflows, see the [launcher parity inventory](launcher-parity.md).

## Build and install

Use a JDK 17 or 21, Gradle 8.13, and an Android SDK with `platforms;android-35`, `build-tools;35.0.0`, `platform-tools`, `ndk;28.2.13676358`, and `cmake;3.31.6` installed. Set `ANDROID_HOME` to that SDK.

```sh
gradle -p android :app:assembleDebug
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
```

The debug APK includes the native launcher and game libraries for `arm64-v8a` and `armeabi-v7a`. No ISO or extracted game files are included.

Both debug and release APKs use the original [`gt3pc.ico`](../gt3pc.ico) artwork with an Android **Enhanced** wordmark. Android 8.0 and later apply the launcher’s adaptive icon mask; Android 7 uses the square fallback.

To produce separate installable APKs instead, run `gradle -p android -Pgt3SplitApks=true :app:assembleDebug`. The files in `android/app/build/outputs/apk/debug/` are `app-arm64-v8a-debug.apk` and `app-armeabi-v7a-debug.apk`.

### Build all APKs

```sh
android/build-apks.sh
```

This builds both ARM64 and ARMv7 debug APKs under `app/build/outputs/apk/debug/` and signed non-debug APKs under `app/build/outputs/apk/release/`, relative to the Android project. The script uses `~/.config/gt3-android/release.p12` (alias `gt3-android`) and `~/.config/gt3-android/release.pass` by default. Set `GT3_KEYSTORE`, `GT3_KEY_ALIAS`, and `GT3_KEYSTORE_PASS_FILE` to point to an existing key elsewhere. Keep the key and password out of the repository and back them up. You can still run Gradle's `:app:assembleDebug` without a release key.

### Publish for Obtainium

The release version is `X.Y.Z.N`: `X.Y.Z` is the upstream GT3 PC Enhanced release present in the fork, and `N` is the Android iteration on that base. For example, `1.0.3.1` is Android iteration 1 on upstream `1.0.3`. Update [`gradle.properties`](gradle.properties) before cutting a release. Increment the iteration on the same base, or reset it to `1` when moving to a newer upstream release. Always increase `gt3VersionCode`, even when the iteration resets.

Commit and push your changes to `main` first. With the GitHub CLI authenticated, run:

```sh
android/build-apks.sh --publish /path/to/release-notes.md
```

The script publishes only the two signed release APKs, with stable ABI-specific asset names. The GitHub tag (`v1.0.3.1`) and Android version name (`1.0.3.1`) match after Obtainium removes the `v` prefix. Add `--preview` to publish a GitHub pre-release instead of marking it as latest. Updates must use the existing release signing key. A release APK cannot update a debug-signed install in place; back up saves before uninstalling the debug build.

In Obtainium, add `https://github.com/drbscl/GT3-ANDROID-ENHANCED` as a GitHub source. Enable **Include pre-releases** to receive previews. Enable CPU architecture filtering, or use an exact APK filter if it offers both:

- ARM64: `^app-arm64-v8a-release\.apk$`
- ARMv7: `^app-armeabi-v7a-release\.apk$`

For the original `android-v0.1.0` preview, the tag and Android version name differ. If Obtainium cannot reconcile them, disable **Reconcile version string with version detected from OS** for that version. See the [Obtainium GitHub source guide](https://wiki.obtainium.imranr.dev/sources/#github).

## Upstream integration and runtime work

Keep the Windows entry point, launcher, renderer and build tree in place. Android owns its UI, JNI and platform implementations here; both platforms compile the same game, engine and disc-format sources where portable. Merge upstream source changes into their existing paths rather than keeping an Android copy of `src/game` or `src/engine`. The descriptor branch in `src/launcher/iso9660.*` and `src/platform/disc_image.*` is the shared storage interface; the Windows path and CHD reader remain the desktop route.

ARM64 loaders use native-width runtime objects while continuing to read the original 32-bit disc formats. The Android renderer consumes the same game packets as the Windows renderer. ARMv7 compiles and links, but gameplay on a 32-bit Android device has not been verified.

Android's game heap uses the shared allocator with native-width addresses and an anonymous mapped arena. This is separate from the serialized asset ABI: it lets the allocator handle memory above 4 GiB on ARM64 but does not make 32-bit asset pointers valid there.

Android's read-only `host:data` drive turns the indexed ISO into the RoFS directory view the game expects. The engine's real TOC lookup and reads of plain and gzip-packed files have been checked on the ARM64 emulator using a synthetic disc.
The original sector reader also reads the ISO's `GT3.VOL` directly for paths that use raw sectors. The ARM64 emulator verified a volume starting at 5 GiB in the ISO and rejection of out-of-bounds reads.
Android reads the ISO's `SYSTEM.CNF` with the same release detection as the Windows launcher. The shared startup language code uses the recognized release to select regional database and product-config paths. Synthetic US, European and Japanese discs verified those lookups on the ARM64 emulator.
The first localized text archive loaded by `game_init`, `text/realtime.dat`, is read directly through its fixed-width offsets on both ABIs. The reader does not rewrite the asset or allocate a second copy.
On ARM64, the `product.gcf` loader also expands fixed-width section offsets into native records. It shares the disc's string bytes instead of copying them; ARMv7 keeps the existing in-place loader.
The course picker reads grid and lap metadata from fixed-width disk offsets rather than native `CourseData` and `Runway` offsets. The ARM64 emulator read these fields from three real PAL courses.
Android builds the original startup course catalog separately from the 3D course relocator. The ARM64 emulator indexed 80 courses from the PAL ISO using the game scheduler and volume worker, selected and reset a forced course, and read the full Laguna Seca file through the original course API.
The original IOP boot script and its interpreter build for both Android ABIs. On the ARM64 emulator, `RaceIOPLoadModules::load` mounted its native service bindings on the game scheduler; the disc client read a retail PAL volume sector, rejected an out-of-range read, and the RTC and SPU2 clients responded. This check stops before full game initialization.
The native RTC service supplies the game's PS2-style JST clock and local-time conversion on Android, including daylight-saving rules for save timestamps.
The shared game formatter builds for both ABIs and sends game log messages to Android's log backend without truncating ARM64 pointers.
All ten shared `src/engine/pgl/pgl_*.cpp` graphics-library sources now compile for ARM64 and ARMv7. Packet headers reserve space for host pointers without changing the DMA/GIF wire records. The font formatter also reads the native variadic ABI, so measuring a string does not consume its arguments before drawing.
Native font loaders expand the game's `font/system.fnt` and `font/system.kf` pointer records without copying texture pixels, names, glyph maps or palettes. On the ARM64 emulator, the real PAL files decoded all four bitmap faces, including the `sw_12` boot face and its glyph texels, and the Kanji archive's 22×22 glyphs and two palettes. Truncated files were rejected.
The shared sound driver and native SPU2 mixer build for both ABIs. Android's OpenSL ES audio output consumes the mixer on the same scheduler clock as the game; playback callbacks, shutdown and restart were exercised on the ARM64 emulator independently of the game.
The original streamed BGM client played a retail PAL ADS track through OpenSL ES from both raw volume sectors and Android's virtual `host:data` drive. Only the desktop build uses Media Foundation for loose MP3 tracks; it is not part of Android's disc playback. The startup console lock and the CD client's GMT and local-time conversions also ran on the Android game scheduler.
The original volume worker also loaded the PAL streamed and sequenced BGM tables and `sound/se.inf`. The ARM64 decoder kept the original names and beat samples in place; the emulator check read the race tracks and their markers, resolved the menu cursor effect's program, and rejected truncated files and invalid marker and bank references.
On ARM64, the `music/music.seq` reader also expands the packed SEQG track references into native pointers, leaving the original event streams in place. The 32-bit build still uses in-place relocation.
The original `mpegif` worker, PSS decoder, menu movie field upload and GS buffer allocator run on Android without Windows' MP4 replacement stack. An ARM64 smoke test presented `stream/opening.pss` from the real PAL ISO to a native surface using GLES, inspected non-black pixels and measured advancing OpenSL ES audio. The disc stream was 640×512 at 25 fps. The smoke test did not start from the launcher or run the full game.
The Android renderer implements the GS sprite blend equation used by opening-movie fades and bitmap text. It keeps the fixed-function fast path and snapshots only the affected rectangle when a sprite needs the destination pixels. The ARM64 emulator verified overlapping draws, scissor clipping, and an over-unity fixed factor against exact RGBA results.
The GLES backend also handles the game's 2D design scale and progressive half-strength passes. An ARM64 emulator readback verified that design scale shifts sprite sampling and resets on the next frame, and that half-strength drawing averages RGB without changing the new alpha.
Android also has a native two-slot memory-card backend under the app's private files directory. The original memory-card worker wrote a save and read it back from a new ARM64 emulator process. It is not exposed in the launcher.
The ARM64 emulator also decoded the PAL memory-card warning icon into native vertices, texture and animation records. A runtime check verified that race error events preserve full-width message pointers and intrusive menu lists compare native addresses.

The original PGL driver now records and presents supported 2D frames through GLES 3 on Android. A smoke test used the original frame, subpacket, sprite and display calls and checked the pixels on two successive native surfaces. The backend also accepts fixed-UV textures and packed and register-list GIF sprites. Both queued and synchronous Tex1 transfers presented pixels from the retail `sw_12` font atlas on the ARM64 emulator, including a synchronous transfer before the first frame.
The shared Tex1 file reader supplies native transfer, variation and palette-animation records without copying texels or palettes. The ARM64 emulator applied a retail car texture variation and reset an animated palette from the PAL `L_akasaka1` course using the original PGL functions. Bitmap fonts and menu images use the same reader.
The original `font_begin`/`font_puts`/`font_end` path also drew the PAL `sw_12` text packet to an Android native surface. Windows keeps its optional DirectWrite overrides; Android uses the disc's bitmap and Kanji fonts.
The original `LinkManager` and `PageLayout` opened the PAL memory-card warning and GT mode home page through the Android volume worker. The smoke test inflated the warning texture and confirmed the GT mode layout exposed 15 pages, one direct Tex1 atlas, and 664 compressed textures. Menu asset loading is not interactive game boot.
The Android renderer also accepts the original unlit VU1 strip and 16-bit triangle packets used by menu images and memory-card icons. An ARM64 emulator check drew a blended textured strip and a field-mode triangle through `pgl_draw_strip` and `tri_draw16`, then sampled the rendered native surface.
Android feeds touch and physical input to the native DualShock 2 endpoint at the original `libpad` boundary. A standalone ARM64 emulator check verified one-read taps, steering and pressure bytes, and clearing held input when replacing or disconnecting a source.
Dynamic VIF packets now keep their host headers separate from quadword-aligned DMA payloads. The ARM64 emulator measured, generated and decoded a strip with the original builder and decoder, and checked that the car database constructor and icon storage retain native addresses.
The Android renderer reports native surface dimensions and EGL swap timing through the original frame-pacing interface. The ARM64 emulator verified presentation on an attached surface and no new swap timestamp after detaching it.
The Android GS backend keeps Tex1 sets that did not fit in VRAM in a separate texture space. The ARM64 emulator switched between an overflow texture and a resident texture with the same GS address through the original `gfx_set_texture_regs`, and verified both pixel values.
Menu factory tables carry both pointer and scalar arguments at native width without changing serialized menu layouts. The ARM64 emulator verified hook lookup and dispatch with a function pointer and object address, and ran the original arcade fade's animation callback.
The original image-pack loader opens the retail race HUD's `display.imgs` on ARM64. Its native texture headers borrow the pixel and palette data from the loaded pack. The emulator found 50 named images in the PAL British-English HUD and checked a texture's transfer data and missing-image lookup.
The original `gs_download_image` call can read back an RGBA target on Android. The ARM64 emulator checked a cropped readback's row order and bytes and a scaled target's downsampled result.
The native model readers expand retail car descriptions, VIF packets and GTM1 model sets without copying command streams, geometry or texels. On ARM64, the GTM1 reader loaded 22 model sets from three PAL courses and five cars, preserved shared paint material tables, decoded more than 350,000 triangles and drove 54 tracks through the original animation routines. This verifies loading and interpretation of the assets, not 3D drawing in the game.
GLES draws prebuilt VIF model parts with the shared decoder, including morphed geometry, vertex colors, the original diffuse/specular and environment-map lighting blocks, and GS texture, alpha, fog and depth state. The model renderer uses the base texture level rather than GS mipmaps and only detects exactly coincident, non-morphed overlays. It does not emulate malformed VIF packets or arbitrary GS memory aliasing.
The native visibility reader expands the retail course grids without copying their visible-part lists. In a standalone ARM64 emulator check, 15 grids from the PAL Laguna Seca, Midfield and Test Course files matched the packed data across 11,520 nearest-point queries.

The ARM64 emulator booted the PAL v2.00 retail ISO (5,428 volume entries) from the launcher with and without the opening movie, then entered a live Mid-Field Time Attack. The debug APK rendered the race well below full speed in the emulator; this is a compatibility check, not a performance target.

## Graphics drivers and performance checks

Android uses the system OpenGL ES driver. The renderer checks the active context for coherent framebuffer fetch: when available, GS blending and destination alpha tests can read the render target without a copy per primitive. Otherwise it uses texture snapshots. **Settings → Diagnostics → Export game log** reports the actual EGL/GLES implementation and which path was selected.

Turnip is a Vulkan driver, not a replacement for this app's GLES driver. The app does not bundle or load custom drivers. The [Retroid Pocket 6](https://www.goretroid.com/products/retroid-pocket-6-handheld) uses Adreno 740; use its system driver for now. On newer Android devices that ship [system ANGLE](https://developer.android.com/games/develop/vulkan/overview#about-angle), ANGLE is an OS-level GLES-on-Vulkan alternative, not native Vulkan or a guarantee of faster rendering.

For performance comparisons, use signed non-debug builds and match the device, driver, internal and output dimensions, course, grid and camera. Super Speedway in Arcade → Single Race supports the expanded grid: choose **Settings → Race → Race Cars → 32 cars**, set **Display → Resolution Scale → 100%**, and check for `GLES: presented race internal 1920x1080` (on a 1080p device) and `PC: grid: place 32` in the game log.

Discard mixed loading/gameplay intervals. Cross-check the game log against SurfaceFlinger presentation timestamps: a rejected frame can count toward the game's frame rate without appearing on screen. Software emulator results do not predict phone or handheld performance.

In one matched ARM64 SwiftShader run at 1920×1080, five complete Mid-Field racing intervals averaged 0.49 fps before the changes and 0.53 fps after. This does not establish a meaningful gameplay speedup. The updated APK also raced at 1080p with the emulator's Apple M1 Pro host renderer, but still reported about 1–1.5 fps. The baseline session crashed in the menu on that driver, so there is no matched host-renderer comparison.

The standalone decoder check matched scalar output in 1,716 cases and was 5.5–17.6× faster for the three measured GS formats (T8, T4, and CT32). This measures decoding only, not frame rate. Neither emulator exposed coherent framebuffer fetch; the RP6's stock Adreno 740 driver does.

On the RP6, the signed build with resident model geometry, a larger bounded texture cache and the race texture fixes presented about 42 fps in a six-car Super Speedway run at 50% render scale (960×540 internal, 1920×1080 output, 120 Hz display, VSync off). That is not a native-1080p or 32-car performance result, and it does not reach 120 fps. The resident mesh shader matched the CPU path byte for byte in 48 standalone Adreno render cases covering morph colors, flat and Gouraud shading, lighting, fog and alpha testing.

The Android emulator started and presented a 32-car Super Speedway race at 1920×1080 internal. Its trace showed 2,013–2,546 texture refreshes avoided per 16 frames by checking for byte-identical GS data after an overwrite. This is an upload-count check, not a hardware FPS or utilization measurement.

For a renderer breakdown, run `adb shell atrace -b 49152 -t 6 -a org.gt3enhanced.android,org.gt3enhanced.android:game gfx sched freq > gt3-trace.txt` during the race. The `PGL Submit` slice and `GLES trace:` entries in logcat report renderer submission, draw counts and (on drivers that expose disjoint timer queries) sampled GPU timings.

## Verify the Android scheduler

The existing EE scheduler suite runs independently of the launcher. It checks priority switches, FIFO order, semaphores, interrupt masking, vblank dispatch and delays.

```sh
cmake -S android/native -B build/android-kernel -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/28.2.13676358/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=24 -DANDROID_STL=c++_static \
  -DGT3_ANDROID_TEST_KERNEL=ON
cmake --build build/android-kernel --target schedtest
adb push build/android-kernel/schedtest /data/local/tmp/gt3-schedtest
adb shell chmod 755 /data/local/tmp/gt3-schedtest
adb shell /data/local/tmp/gt3-schedtest
```
