# KindleHF Console Emulator (NES + SNES)

Native C emulator frontend for jailbroken Kindle devices running firmware 5.16.3 or newer. First target: Kindle Basic 10th Generation (2019), firmware 5.16.8. See [legal.md](legal.md) for ROM, copyright, trademark, and third-party license notices.

The GTK2 shell, ROM picker, touchscreen handling, and FBInk framebuffer renderer are shared by both systems. The NES and SNES emulation cores remain separate:

- **NES:** pinned xboot/libxnes core, with the repository's mapper compatibility patch.
- **SNES:** pinned Snes9x libretro core, built as an optional shared library and loaded at runtime through the libretro ABI. It is not statically linked into the frontend.
- **Display:** direct FBInk framebuffer rendering by default (the previously working path), with optional GTK2/X11 rendering for cleaner e-ink updates.
- **Input:** Linux evdev touchscreen.
- **UI:** GTK2 Open Game / Display Options / Fullscreen / Quit toolbar, plus in-game display settings and a touch-friendly file picker.
- **Audio:** disabled.
- **E-ink:** emulation advances one core frame at a time; display updates have an adjustable 1–60 FPS cap (default 30). GTK2 delegates refresh behavior to Kindle OS; FBInk uses direct A2 updates and produces more ghosting. Neither mode guarantees the panel itself refreshes at the selected rate.

**Snes9x license restriction:** the optional SNES core is provided under its upstream non-commercial/personal-use license, not the project's GPL license. Do not use it in a commercial product or commercial bundle without permission from the Snes9x copyright holders. See [THIRD_PARTY_LICENSES/Snes9x-NONCOMMERCIAL.txt](THIRD_PARTY_LICENSES/Snes9x-NONCOMMERCIAL.txt).

## Repository layout

- `src/main.c`: shared GTK2/FBInk frontend, game lifecycle, touchscreen controls, and frame scaling
- `src/snes_core.c` / `src/snes_core.h`: dynamic libretro host for the optional SNES core
- `src/file_picker.c`: GTK2 ROM picker for NES and SNES file extensions
- `build.sh`: reproducible KindleHF ARM build, including the optional Snes9x shared core
- `.github/workflows/kindlehf.yml`: public GitHub Actions build, host tests, and installation packaging
- `tests/`: generated NES test ROM, picker tests, mapper tests, and a mock-libretro SNES bridge test
- `documents/NES Emulator.sh`: legacy-compatible SH Integration scriptlet; displays as “KindleHF Emulator”

## Supported ROM extensions

- NES: `.nes`
- SNES: `.sfc`, `.smc`, `.swc`, `.fig`, `.bs`, `.st`

The picker starts at `/mnt/us`, lists folders first, and remembers the last directory. ROMs can remain in any folder under Kindle USB storage; no `nes/roms/` staging folder is required.

## Supported NES cartridge mappers

The pinned libxnes revision includes mapper implementations for 0, 1, 2, 3, 4, 7, 15, 66, 79, 87, 113, 140, 177, 225, and 241. Not all games or cartridge variants are guaranteed.

## Build and test

The public GitHub Actions workflow:

1. Downloads the pinned KOReader KindleHF toolchain and verifies its SHA-256.
2. Checks out pinned FBInk, libxnes, Snes9x, and Kindle SDK sources.
3. Builds the NES executable and ARM hard-float Snes9x libretro shared library.
4. Runs host-side ROM, mapper, picker, and mock-libretro SNES bridge tests.
5. Verifies ARM ELF/ABI attributes and runtime dependencies.
6. Uploads an installation ZIP and a source archive containing the pinned upstream sources and license notices.

For a local Linux build: `bash ./build.sh`.

Toolchain: `arm-kindlehf-linux-gnueabihf`, KOReader koxtoolchain 2026.08, plus KindleModding Kindle SDK (pinned commit) to link against firmware GTK2/GLib libraries. Compiler flags target ARMv7 hard-float with NEON and Cortex-A7 tuning. KindleHF is the target documented for Kindle firmware >= 5.16.3; do not substitute `kindlepw2`.

## Runtime details

The launcher stages both the executable and optional SNES shared library under `/var/tmp` before starting the app because Kindle USB storage may be mounted `noexec`. It exports `KINDLEHF_SNES_CORE` to point at the staged core. If the SNES library is absent, NES games remain available and SNES games report a clear load error.

The frontend advances the active core one frame per GLib timer callback while keeping the GTK2 main loop active. Display refresh pacing is separate from emulation pacing and is controlled by the Display Settings FPS slider. Settings persist in `/mnt/us/nes/config.ini`; runtime diagnostics are written to `/mnt/us/nes/nes.log`.

## Current limitations

- No audio output.
- Save states are not wired into the frontend. SNES battery-backed SRAM is automatically loaded from and saved to `/mnt/us/nes/saves/<ROM name>.srm` when a game starts and when it is unloaded.
- SNES core options are left at upstream defaults; the current frontend does not expose the Snes9x option menu.
- Touchscreen discovery and coordinate orientation use FBInk device quirks and generic evdev ABS/BTN_TOUCH events. Physical Kindle testing is required to confirm event-node selection and touch calibration.
- The maximum FPS value is a display-update target, not a promise of physical panel refresh rate. Actual speed depends on the Kindle panel, refresh backend, and SNES game workload.
- A successful cross-build and mock-libretro test do not prove that all commercial or homebrew games run correctly on a physical Kindle.

## ROM loading troubleshooting

The emulator writes the selected ROM path, file size, NES header/mapper details, and core initialization result to `/mnt/us/nes/nes.log`. If an SNES ROM does not start, confirm that the Snes9x shared library is installed at `/mnt/us/nes/bin/snes9x_libretro.so`, then share the complete log. No commercial ROMs, BIOS files, or game assets are included.

## NES 2.0 and CHR-RAM compatibility

The frontend normalizes basic NES 2.0 headers that use 8-bit linear PRG/CHR bank counts and no submapper or extended mapper ID. Cartridges without CHR-ROM receive writable compatibility CHR memory for the bundled libxnes mapper implementations. Extended/exponent ROM sizes, extended mapper IDs, and nonzero submappers remain unsupported. Host CI includes a synthetic NES 2.0 MMC1/CHR-RAM cartridge test that loads the core, verifies CHR writes, and steps a frame.

See `README-INSTALL.txt` in the installation ZIP for installation, controls, and recovery steps.
