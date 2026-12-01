# SNES Performance Investigation and Test Plan

## Scope

This work targets SNES rendering and frame pacing on the Kindle Basic 10th Generation (2019), while preserving the existing GTK2 frontend, direct 8-bpp framebuffer path, FBInk integration, NES core, ROM picker, and touchscreen layout.

## Baseline source findings

### KindleHF

- The frontend emulates seven frames in a tight batch before submitting one A2 game update. At a nominal 60 Hz core rate, that caps display submissions at about 8.6 per second before accounting for rendering or FBInk overhead.
- The SNES frontend receives an XRGB8888/RGB565/0RGB1555 libretro frame. The bridge copies/converts each callback into a reusable XRGB8888 frame buffer.
- The display conversion loop performs nearest-neighbor X/Y integer divisions and a grayscale division for each output pixel, then applies a 4x4 ordered dither.
- The mapped framebuffer is copied row-by-row through a per-byte loop, then FBInk is asked to submit the refresh.
- The SNES shared library is already built for ARMv7-A / Cortex-A7 / NEON / hard-float with `-O2`. Compiler flags alone were not an obvious missing optimization.

### Gambatte-K2 reference

The checked-in Gambatte-K2 README documents an ARM NEON conversion path, a 65,536-entry RGB565-to-grayscale lookup table, a reusable 8-bit grayscale frame, nearest-neighbor scaling, ordered dithering, and both FBInk and XCB shared-memory rendering modes.

Its checked-in frontend source also shows a per-frame core worker paced against a roughly 16.7 ms frame interval, instead of running several emulated frames before each UI update. Touch input is handled by a separate worker that polls the Linux input device.

These are architectural references, not code copied into KindleHF. The reference repository is GPL-3.0, compatible with KindleHF's GPL-3.0-or-later frontend, but this change reuses ideas only. The separately loaded Snes9x core remains under its existing non-commercial/personal-use license; that license and its distribution conditions are unchanged.

## Changes in this optimization branch

1. Precompute nearest-neighbor X/Y maps when source geometry or viewport dimensions change. The hot rendering loop no longer performs two coordinate divisions per output pixel.
2. Replace SNES per-pixel grayscale division by a 256-based integer approximation using weights 77/151/28. The NES luminance conversion remains unchanged. The SNES path retains the existing 4x4 ordered dither and black/white output.
3. Keep first-frame diagnostic pixel statistics, but stop updating min/max/dark-pixel counters on every subsequent pixel.
4. Keep the default display batch at seven emulated frames (about 8.6 nominal direct-FBInk submissions/sec at 60 Hz). A temporary three-frame default caused excessive ghosting on the tested Kindle and is no longer the default. The batch remains configurable from 1 through 7 with `KINDLEHF_DISPLAY_BATCH`, but lower values should only be used for controlled experiments. This is a mitigation for the direct-FBInk path, not a replacement for Gambatte-K2's default XCB SHM rendering mode.
5. Add timing instrumentation that separates `retro_run` execution from libretro video callback copying, scaling/dithering, framebuffer copy, and FBInk refresh submission.
6. Use `memcpy` for each non-inverted framebuffer row; retain the existing per-pixel inversion path when the framebuffer is inverted.
7. Leave Snes9x ARM/NEON compiler settings unchanged: the existing build already targets the device's ARMv7-A NEON hard-float ABI.

## Runtime profiling

After at least 120 SNES frames, KindleHF emits a line similar to:

```
SNES PERF: emu=... fps display=... fps core=... ms/frame video-copy=... ms/frame scale+dither=... ms/display fb-copy=... ms/display refresh-submit=... ms/display batch=...
```

- `emu`: completed emulated frames per wall-clock second.
- `display`: rendered/submitted game frames per wall-clock second.
- `process-cpu`: process CPU time divided by wall-clock time, expressed as a percentage (it can exceed 100% if multiple threads run concurrently).
- `core`: time spent inside `retro_run`, excluding the measured video callback.
- `video-copy`: time spent in the frontend's libretro video callback copying/converting the core frame.
- `scale+dither`: frontend source scaling and grayscale/dither conversion time.
- `fb-copy`: CPU time copying the prepared grayscale rectangle into the mapped framebuffer.
- `refresh-submit`: time spent submitting the FBInk refresh request. This is not the physical e-ink panel completion time.

The log reports averages over a rolling window. The first display composition is excluded from the rolling core-frame count.

## Validation

CI runs the existing NES, ROM compatibility, GTK2 picker, framebuffer blit, and mock-libretro SNES tests, then runs the pinned ARM Kindle cross-build and ABI/dependency checks.

Physical Kindle measurements are still required to establish the actual panel refresh cadence and user-perceived smoothness. For a controlled comparison, use the same SNES ROM, scene, orientation, and firmware:

1. The normal launcher (`/mnt/us/documents/NES Emulator.sh`) uses the default batch of 7. Record several `SNES PERF` lines from `/mnt/us/nes/nes.log`.
2. For a controlled comparison only, temporarily add `export KINDLEHF_DISPLAY_BATCH=3` in the launcher before the final `"$TMPBIN" "$BROWSE_ROOT"` invocation, launch the same ROM/scene, and compare ghosting. Remove the temporary export afterward.
3. Avoid batch 1 for normal play: it submits updates too frequently for this direct-FBInk path and can worsen ghosting.
4. Repeat with at least two games, including one with a busy scene.
5. Test NES launch, gameplay, touch controls, pause/resume, return-to-library, and ROM switching to check for regressions.

Do not interpret FBInk submission latency as physical panel refresh time. A camera recording or external high-speed observation is needed to measure actual visible update cadence.

## Measurement status and limitations

No physical Kindle was available to this source-edit/build session. Therefore no before/after hardware FPS, CPU utilization, panel refresh rate, or input-latency improvement is claimed here. The original baseline's seven-frame cadence is established from source; all measured device results must come from the runtime profiling output above.

The Kindle e-ink panel and Snes9x emulation workload remain hard limits. Some SNES games or enhancement-chip workloads may not sustain full-speed emulation on the Cortex-A7 even after frontend rendering overhead is reduced.
