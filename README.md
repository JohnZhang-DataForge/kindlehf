# KindleHF Console Emulator (NES + SNES)

Native C emulator frontend for jailbroken Kindle devices running firmware 5.16.3 or newer. First target: Kindle Basic 10th Generation (2019), firmware 5.16.8. See [legal.md](legal.md) for ROM, copyright, trademark, and third-party license notices.

The GTK2 shell, ROM picker, touchscreen handling, and FBInk framebuffer renderer are shared by both systems. The NES and SNES emulation cores remain separate:

- **NES:** pinned xboot/libxnes core, with the repository's mapper compatibility patch.
- **SNES:** pinned Snes9x libretro core, built as an optional shared library and loaded at runtime through the libretro ABI. It is not statically linked into the frontend.
- **Display:** FBInk raw framebuffer output for gameplay; Kindle GTK2/X11 window for the ROM picker.
- **Input:** Linux evdev touchscreen.
- **UI:** GTK2 Open Game / Options / Fullscreen / Quit toolbar, plus a touch-friendly file picker.
- **Audio:** optional Bluetooth headphones/speakers through the Kindle firmware GStreamer `mixersink`; pair the device in Kindle Settings before starting a game. Audio can be toggled from the in-game MENU.
- **Rendering:** selectable High Quality / Balanced / Fast modes. Lower-quality modes sample fewer output pixels and replicate blocks to reduce CPU work in the grayscale renderer.
- **E-ink:** seven emulated frames per display update; monochrome Bayer conversion and A2 game updates. This is not 60 Hz display output.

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
4. Runs host-side ROM, mapper, picker, mock-libretro SNES bridge, framebuffer blit, and render-quality scaling tests.
5. Verifies ARM ELF/ABI attributes and runtime dependencies.
6. Uploads an installation ZIP and a source archive containing the pinned upstream sources and license notices.

For a local Linux build: `bash ./build.sh`.

Toolchain: `arm-kindlehf-linux-gnueabihf`, KOReader koxtoolchain 2026.08, plus KindleModding Kindle SDK (pinned commit) to link against firmware GTK2/GLib libraries. Compiler flags target ARMv7 hard-float with NEON and Cortex-A7 tuning. KindleHF is the target documented for Kindle firmware >= 5.16.3; do not substitute `kindlepw2`.

## Runtime details

The launcher stages both the executable and optional SNES shared library under `/var/tmp` before starting the app because Kindle USB storage may be mounted `noexec`. It exports `KINDLEHF_SNES_CORE` to point at the staged core. If the SNES library is absent, NES games remain available and SNES games report a clear load error.

The frontend advances the active core in bounded GLib timer callbacks while keeping the GTK2 main loop active. NES mono and SNES stereo samples are streamed through a bounded background queue to the Kindle firmware GStreamer `mixersink`, which routes audio to a paired Bluetooth headset or speaker. This avoids starving X11/GTK event dispatch after a ROM is selected. Runtime diagnostics are written to `/mnt/us/nes/nes.log`; SNES battery-save behavior and real-device performance still need validation.

The in-game MENU cycles render quality between **HIGH QUALITY** (full-resolution sampling with Bayer dithering), **BALANCED** (one source-pixel lookup per 2x2 output block), and **FAST** (one lookup per 4x4 output block, with simple black/white thresholding). Balanced reduces renderer source-pixel lookups by up to 4x; Fast reduces them by up to 16x. This speeds up framebuffer conversion work, but does not make the NES/SNES emulation core run faster or increase the Kindle's physical e-ink refresh rate. Lower settings look increasingly blocky.

## Current limitations

- Bluetooth pairing is managed by Kindle Settings; the emulator does not provide device scanning or pairing. Physical-device audio testing is still required for each firmware/model combination.
- Three persistent save-state slots are available per ROM from the in-game MENU. Save files are stored in `/mnt/us/nes/saves/` and are checked against the ROM checksum. Battery-backed SRAM persistence is a separate feature.
- SNES core options are left at upstream defaults; the current frontend does not expose the Snes9x option menu.
- Touchscreen discovery and coordinate orientation use FBInk device quirks and generic evdev ABS/BTN_TOUCH events. Physical Kindle testing is required to confirm event-node selection and touch calibration.
- The e-ink display is updated in batches; emulation cadence and display refresh cadence are separate.
- A successful cross-build and mock-libretro test do not prove that all commercial or homebrew games run correctly on a physical Kindle.

## ROM loading troubleshooting

The emulator writes the selected ROM path, file size, NES header/mapper details, and core initialization result to `/mnt/us/nes/nes.log`. If an SNES ROM does not start, confirm that the Snes9x shared library is installed at `/mnt/us/nes/bin/snes9x_libretro.so`, then share the complete log. No commercial ROMs, BIOS files, or game assets are included.

## NES 2.0 and CHR-RAM compatibility

The frontend normalizes basic NES 2.0 headers that use 8-bit linear PRG/CHR bank counts and no submapper or extended mapper ID. Cartridges without CHR-ROM receive writable compatibility CHR memory for the bundled libxnes mapper implementations. Extended/exponent ROM sizes, extended mapper IDs, and nonzero submappers remain unsupported. Host CI includes a synthetic NES 2.0 MMC1/CHR-RAM cartridge test that loads the core, verifies CHR writes, and steps a frame.

See `README-INSTALL.txt` in the installation ZIP for installation, controls, and recovery steps.
