# Android GLES pixel regression

This standalone Android executable feeds a synthetic packet in the retail
`T173_race_smoke.cpp` format to the real `GlesSpriteExecutor`. It runs the
production display blit into an EGL pbuffer and compares the resulting
RGBA pixels. No APK, game data, or retail ISO is required.

The packet contains two disjoint textured strips, each seeded by two
XYZF3/no-kick vertices. Both strips must render and the full gap must remain
clear. A second case varies Q across the second strip and checks point-sampled
texels that distinguish perspective-correct sampling from affine sampling.

The texture working-set case reads every cell of 1,056 distinct 1×1 TEX0
textures, first in forward order, then in reverse after overwriting and
restoring texture 17 and changing texture 1,037 (zero-based). The snapshot
case draws 65 overlapping 256×256 views backed by sparse uploads, enough
to exceed the raw snapshot budget, and then verifies that a restored texel
and a changed texel shared by two views read correctly. Both cases check
display pixels, not cache counters, memory usage, or timings.

The integer blend case checks unblended source and destination baselines,
source-only blending with truncation and saturation, a destination-alpha
equation, stored source alpha, and PABE's low-alpha bypass.

The destination-alpha case checks both DATE polarities against RGBA8 pixels
with alpha `0x7f` and `0x80`. A second draw applies a partial FBMSK to one row
and checks the exact RGBA bit merge against the prior DATE results, leaving
the other row as a DATE-only control.

The alpha-to-depth case draws a color pattern, then point-samples that same
PSMCT32 frame one texel right and down. The pass writes depth only for source
alpha not equal to zero (including `0x01`, `0x7f`, and `0x80`) and must leave
every RGBA byte unchanged. A competing draw then reveals exactly which
pixels acquired the new depth. The same oracle applies with the default
path or with `debug.gt3.depth_only_self_read=0` set before launching to force
the legacy snapshot path.

The resident model case draws two independently colored meshes in one scene,
including a batch that starts after earlier vertices and indices and morphs
both position and color. It then retires one mesh and draws the surviving and
replacement meshes together, checking the display colors and that the retired
mesh's location stays clear.

On GLES implementations with coherent framebuffer fetch, two overlapping
resident triangle pairs check the exact destination-alpha blend RGBA where
the source passes depth and the original RGBA where it is occluded. The
no-discard and regular (alpha test `Always`) model shaders must produce
identical images. The uploaded-texture case checks every RGBA pixel for
both the uploaded and generic samplers, covering four-tap magnification,
point minification, GS region repeat, destination-alpha blending, and
DATE with a source-alpha test and blend factor. These resident fetch cases
are skipped when the GLES context does not advertise
`GL_EXT_shader_framebuffer_fetch`; an advertised extension that fails to
initialize is a test failure. The integer blend and DATE cases still run
through texture snapshots on contexts without coherent fetch.

For same-APK A/B, set `debug.gt3.fetch_uploaded` to `0` before launching
the process to keep coherent fetch but use the generic sampler. The
independent `debug.gt3.fetch_early_depth=0` setting selects the regular
discard-capable shader whether or not uploaded specialization is enabled.

The CSM1 palette case checks that reloading a rewritten palette changes
only the affected color, while the texture indices and a second palette
stay unchanged.

Build with the Android NDK and Ninja, then select an Android serial you own
with GLES 3 support (use `adb devices` to identify it):

```sh
cmake -S android/native -B build/android-gles-test -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/28.2.13676358/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=24 -DANDROID_STL=c++_static \
  -DGT3_ANDROID_TEST_GLES=ON
cmake --build build/android-gles-test --target gles_pixel_test
adb -s "$SERIAL" push build/android-gles-test/gles_pixel_test /data/local/tmp/gt3-gles-pixel-test
adb -s "$SERIAL" shell chmod 755 /data/local/tmp/gt3-gles-pixel-test
adb -s "$SERIAL" shell /data/local/tmp/gt3-gles-pixel-test
```

For an emulator with a different ABI, set `ANDROID_ABI` to match. On a submit
failure, look for the GLES rejection in `adb -s "$SERIAL" logcat -d -s GT3`.
This is a pixel correctness check, not a window/compositor or race performance
check. Signed 1080p/32-car timings require separate real-device measurements.
