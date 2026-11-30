# KindleHF Console Emulator (NES + SNES)

Native C emulator frontend for jailbroken Kindle devices running firmware 5.16.3 or newer. First target: Kindle Basic 10th Generation (2019), firmware 5.16.8. See [legal.md](legal.md) for ROM, copyright, trademark, and third-party license notices.

The GTK2 shell, ROM picker, touchscreen handling, and FBInk framebuffer renderer are shared by both systems. The NES and SNES emulation cores remain separate:

- **NES:** pinned xboot/libxnes core, with the repository's mapper compatibility patch.
- **SNES:** pinned Snes9x libretro core, built as an optional shared library and loaded at runtime through the libretro ABI. It is not statically linked into the frontend.
- **Display:** FBInk raw framebuffer output for gameplay; Kindle GTK2/X11 window for the ROM picker.
- **Input:** Linux evdev touchscreen.
- **UI:** GTK2 Open Game / Options / Fullscreen / Quit toolbar, plus a touch-friendly file picker.
- **Audio:** NES and SNES PCM audio is streamed through the Kindle firmware GStreamer `mixersink` to a paired Bluetooth A2DP headset. Pairing is managed in Kindle Settings; no ALSA or BlueZ stack is installed by this project.
- **E-ink:** seven emulated frames per display update; monochrome Bayer conversion and A2 game updates. This is not 60 Hz display output.

**Snes9x license restriction:** the optional SNES core is provided under its upstream non-commercial/personal-use license, not the project's GPL license. Do not use it in a commercial product or commercial bundle without permission from the Snes9x copyright holders. See [THIRD_PARTY_LICENSES/Snes9x-NONCOMMERCIAL.txt](THIRD_PARTY_LICENSES/Snes9x-NONCOMMERCIAL.txt).

## Repository layout

- `src/main.c`: shared GTK2/FBInk frontend, game lifecycle, touchscreen controls, and frame scaling
- `src/snes_core.c` / `src/snes_core.h`: dynamic libretro host for SNES video, audio, and serialization
- `src/audio_output.c` / `src/audio_output.h`: buffered FIFO audio bridge to the Kindle firmware GStreamer `mixersink`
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
4. Runs host-side ROM, mapper, picker, NES save-state, and mock-libretro SNES audio/serialization bridge tests.
5. Verifies ARM ELF/ABI attributes and runtime dependencies.
6. Uploads an installation ZIP and a source archive containing the pinned upstream sources and license notices.

For a local Linux build: `bash ./build.sh`.

Toolchain: `arm-kindlehf-linux-gnueabihf`, KOReader koxtoolchain 2026.08, plus KindleModding Kindle SDK (pinned commit) to link against firmware GTK2/GLib libraries. Compiler flags target ARMv7 hard-float with NEON and Cortex-A7 tuning. KindleHF is the target documented for Kindle firmware >= 5.16.3; do not substitute `kindlepw2`.

## Runtime details

The launcher stages both the executable and optional SNES shared library under `/var/tmp` before starting the app because Kindle USB storage may be mounted `noexec`. It exports `KINDLEHF_SNES_CORE` to point at the staged core. If the SNES library is absent, NES games remain available and SNES games report a clear load error.

The frontend advances the active core in bounded GLib timer callbacks while keeping the GTK2 main loop active. This avoids starving X11/GTK event dispatch after a ROM is selected. Runtime diagnostics are written to `/mnt/us/nes/nes.log`. Audio samples are buffered off the GTK thread and sent through a FIFO to the Kindle's `mixersink`; if no Bluetooth audio device is connected, the game continues silently.

## Current limitations

- Bluetooth audio requires headphones/speakers to be paired and connected in Kindle Settings > Wi-Fi & Bluetooth > Bluetooth Devices. Pairing and device selection are not controlled by KindleHF.
- Save State and Load State in the in-game MENU provide one persistent quick-save slot per ROM under `/mnt/us/nes/saves/`. The file is checked against the ROM path, system, and save-state format version.
- Save-state files are core/build-format dependent; do not expect them to survive incompatible emulator/core upgrades. SNES battery-backed SRAM persistence is separate and has not yet been implemented or validated.
- SNES core options are left at upstream defaults; the current frontend does not expose the Snes9x option menu.
- Touchscreen discovery and coordinate orientation use FBInk device quirks and generic evdev ABS/BTN_TOUCH events. Physical Kindle testing is required to confirm event-node selection and touch calibration.
- The e-ink display is updated in batches; emulation cadence and display refresh cadence are separate.
- Host tests and a successful cross-build do not prove that Bluetooth audio, save-state restore, or all commercial/homebrew games behave correctly on a physical Kindle. Device validation is still required.

## ROM loading troubleshooting

The emulator writes the selected ROM path, file size, NES header/mapper details, and core initialization result to `/mnt/us/nes/nes.log`. If an SNES ROM does not start, confirm that the Snes9x shared library is installed at `/mnt/us/nes/bin/snes9x_libretro.so`, then share the complete log. No commercial ROMs, BIOS files, or game assets are included.

## NES 2.0 and CHR-RAM compatibility

The frontend normalizes basic NES 2.0 headers that use 8-bit linear PRG/CHR bank counts and no submapper or extended mapper ID. Cartridges without CHR-ROM receive writable compatibility CHR memory for the bundled libxnes mapper implementations. Extended/exponent ROM sizes, extended mapper IDs, and nonzero submappers remain unsupported. Host CI includes a synthetic NES 2.0 MMC1/CHR-RAM cartridge test that loads the core, verifies CHR writes, and steps a frame.

See `README-INSTALL.txt` in the installation ZIP for installation, controls, and recovery steps.
