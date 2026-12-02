# SNES Performance and Display Modes

## Display controls

KindleHF now follows the two-mode approach used by Gambatte-K2:

- **GTK2/X11 (optional):** renders the reusable grayscale screen buffer into a fullscreen GTK2 drawing area. Kindle OS manages e-ink updates. This is the cleaner-image / lower-ghosting mode, but refresh cadence is controlled by the OS and panel.
- **FBInk direct (default):** copies grayscale pixels into the mapped framebuffer and submits direct FBInk refreshes. This can provide faster visible updates, but causes more ghosting and should be treated as a speed-over-quality option.

The Display Settings dialog is available from the launcher Options button and from MENU during gameplay. It contains an FBInk direct-mode toggle and a maximum display FPS slider from 1 to 60. The default is FBInk direct at 30 FPS. Older version-1 settings are migrated to this known-good renderer. Settings persist in `/mnt/us/nes/config.ini`:

```ini
[General]
settings_version=2
fbink_mode=true
max_fps=30
```

The FPS value caps how often the frontend presents a new game frame. It does not change the SNES core's native frame rate or guarantee the e-ink panel physically refreshes at that rate. A 60 FPS setting means "present no more often than 60 times per second"; the Kindle display, OS, selected renderer, and game workload remain the limiting factors.

## Frame pacing

The previous implementation ran seven emulated frames in one callback before presenting a frame, limiting nominal display submissions to about 8.6 per second at a 60 Hz core rate. The frontend now runs one emulated core frame per GLib timer callback and tracks two independent deadlines:

1. **Core deadline:** follows the emulation core's native frame interval.
2. **Display deadline:** follows the selected maximum FPS setting.

This allows the core to continue at its native cadence while the frontend skips intermediate frames when the display FPS cap is lower. It also keeps the GTK2 main loop responsive between core frames.

## Rendering optimizations

- Precompute nearest-neighbor X/Y maps when source geometry or viewport dimensions change.
- Replace SNES per-pixel grayscale division with a 256-based integer approximation using weights 77/151/28. The NES luminance conversion remains unchanged.
- Keep first-frame diagnostic pixel statistics, but stop updating min/max/dark-pixel counters on every subsequent pixel.
- Use `memcpy` for framebuffer row copies in FBInk mode when grayscale inversion is not required.
- Reuse the existing grayscale screen and game buffers; GTK2 mode copies only changed rectangles into the screen buffer and queues the corresponding drawing-area region; GDK RGB is explicitly initialized before that renderer is used.

## Profiling

After at least 120 SNES frames, KindleHF emits a line similar to:

```
SNES PERF: emu=... fps display=... fps target=... mode=GTK2|FBInk process-cpu=... core=... video-copy=... scale+dither=... fb-copy=... present=...
```

- `emu`: completed emulated frames per wall-clock second.
- `display`: rendered/presented game frames per wall-clock second.
- `target`: selected maximum display FPS.
- `mode`: active GTK2/X11 or FBInk direct renderer.
- `process-cpu`: process CPU time divided by wall-clock time.
- `core`: time spent inside `retro_run`, excluding the measured video callback.
- `video-copy`: time spent copying/converting the core's video callback.
- `scale+dither`: frontend scaling and grayscale conversion time.
- `fb-copy`: CPU time copying pixels into the mapped framebuffer (FBInk mode).
- `present`: time spent queueing the GTK2 redraw or submitting the FBInk refresh request. It is not physical panel completion time.

## Validation

CI runs the host-side NES, ROM compatibility, GTK2 picker, framebuffer blit, and mock-libretro SNES tests, then performs the pinned ARM Kindle cross-build and ABI/dependency checks.

Physical Kindle testing is still required. Compare both modes using the same ROM, scene, orientation, and FPS setting:

1. Start with the default FBInk direct mode at 30 FPS and note smoothness and ghosting.
2. Open MENU → Display Settings, disable FBInk direct mode to try GTK2, and compare the image.
3. Try 45 and 60 FPS in FBInk mode; reduce the setting if ghosting or queued refreshes become excessive.
4. Repeat with at least two games, including one with a busy scene.
5. Test NES and SNES launch, gameplay, touch controls, pause/resume, display-mode switching, return-to-library, and ROM switching.

Do not interpret FBInk submission latency or the configured FPS as the physical e-ink refresh rate. A camera recording or external high-speed observation is needed to measure visible panel cadence.

## Measurement status and limitations

No physical Kindle was available to this source-edit/build session. Therefore no before/after hardware FPS, panel refresh rate, ghosting, CPU utilization, or input-latency improvement is claimed. The default FBInk renderer preserves the previously working framebuffer path. GTK2 remains an optional mode and still requires physical Kindle validation.

The Kindle e-ink panel and Snes9x emulation workload remain hard limits. Some SNES games or enhancement-chip workloads may not sustain full-speed emulation on the Cortex-A7 even after frontend rendering overhead is reduced.
