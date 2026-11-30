KINDLEHF EMULATOR — INSTALLATION
=================================

VERSION 0.2.0 — NES + SNES SUPPORT PREVIEW
------------------------------------------

TARGET
------
Kindle Basic 10th Generation (2019), jailbroken, firmware 5.16.8.
Requires SH Integration (scriptlets). This is NOT a KUAL/KPM package.

INSTALL
-------
1. Connect the Kindle by USB and open its USB storage.
2. Copy the "documents" and "nes" folders from this ZIP to the Kindle storage root. Merge with existing folders if prompted; do not delete existing files.
3. Keep legally obtained, unmodified ROM files anywhere under /mnt/us, including nested folders. No nes/roms staging folder is required.
4. Safely eject the Kindle.
5. Return to the Kindle library and tap "KindleHF Emulator". The GTK2 main window appears; tap "Open Game" to choose a ROM.

EXPECTED DEVICE PATHS
---------------------
/mnt/us/documents/NES Emulator.sh
/mnt/us/nes/bin/nes
/mnt/us/nes/bin/snes9x_libretro.so
/mnt/us/nes/saves/

The launcher stages the executable and SNES shared library under /var/tmp before running them because USB storage may be mounted noexec. The GTK2 app defaults DISPLAY to :0. Runtime diagnostics are appended to:
/mnt/us/nes/nes.log

ROM FORMATS
-----------
- NES: .nes
- SNES: .sfc, .smc, .swc, .fig, .bs, .st

The picker starts at /mnt/us, lists directories first, and remembers the last directory. Tap a folder to enter it; tap a ROM to launch it.

CONTROLS
--------
Main window:
- Open Game: choose an NES or SNES ROM.
- Options: display build/runtime information.
- Fullscreen: toggle the GTK2 main window.
- Quit: exit the emulator.

NES gameplay:
- D-pad: lower-left.
- A/B: lower-right.
- SELECT/START: lower middle.
- BACK: upper-left, returns to the emulator window.
- MENU: top center; opens Save State / Load State / Resume / Back to Library / Quit Emulator.
- PAUSE/RESUME: upper-right.

SNES gameplay:
- D-pad: lower-left.
- Y: left face button; X: upper face button.
- B: lower face button; A: right face button.
- L/R: shoulder buttons above the face-button cluster.
- SELECT/START: lower middle.
- BACK, MENU, and PAUSE/RESUME use the same top-bar positions as NES.

SAVE STATES
-----------
- Tap MENU, then SAVE STATE to write the current game state.
- Tap MENU, then LOAD STATE to restore the most recent quick-save for that ROM.
- One quick-save slot is kept per ROM under /mnt/us/nes/saves/.
- Save files are checked against the ROM path, emulator system, and save-state format version. Incompatible core upgrades may require a new save.
- Save states are separate from cartridge battery-backed SRAM saves.

The current Kindle reports one multitouch slot, so simultaneous multi-finger button combinations may not be supported.

NOTES AND LIMITATIONS
---------------------
- Pair Bluetooth headphones or speakers in Kindle Settings > Wi-Fi & Bluetooth > Bluetooth Devices before launching a game. KindleHF uses the firmware audio output; it does not pair devices itself.
- Audio is streamed through the Kindle firmware GStreamer mixersink. If no Bluetooth audio device is connected or the firmware audio plugin is unavailable, the game continues silently and the reason is logged in nes/nes.log.
- SNES battery-backed SRAM persistence is separate from save states and is not yet implemented or validated.
- The SNES core is a separate optional Snes9x libretro shared library. If it is missing, NES remains available but SNES ROMs cannot start.
- Snes9x is licensed for non-commercial/personal use only. Commercial users must obtain permission from the copyright holders. The license text is included at THIRD_PARTY_LICENSES/Snes9x-NONCOMMERCIAL.txt.
- E-ink refreshes are batched; the display does not update at 60 FPS.
- Cross-compilation and host tests do not replace testing on a physical Kindle.

TROUBLESHOOTING
---------------
Launcher is visible but reports a missing binary:
  Check that nes/bin/nes exists and is executable after copying.

NES launches but SNES ROMs do not:
  Check that nes/bin/snes9x_libretro.so exists. The launcher stages it to /var/tmp and exports KINDLEHF_SNES_CORE. Inspect nes/nes.log for dlopen or ROM-loading errors.

Tapping the launcher returns immediately:
  Inspect /mnt/us/nes/nes.log. Confirm SH Integration is installed and its privilege helper is functional. The emulator needs framebuffer and evdev access.

"TOUCH INPUT NOT FOUND":
  The frontend could not find a compatible evdev touchscreen. Device-specific event-node support or permissions may be required; this is not fixed by changing ROMs.

Touch controls are visible but do not respond:
  Inspect /mnt/us/nes/nes.log. The diagnostic build records the selected event device name, raw input events, mapped touch coordinates, and controller masks. If coordinates appear but are rotated or mirrored, the logged axis ranges and swap/mirror values identify the calibration problem. Send the complete log for diagnosis.

Cannot leave a game:
  Tap BACK in the upper-left to return to the emulator window. Tap MENU in the top center, then choose BACK TO LIBRARY or QUIT EMULATOR. PAUSE/RESUME is in the upper-right; it does not exit the game.

No Bluetooth audio:
  Pair and connect the headphones in Kindle Settings > Wi-Fi & Bluetooth > Bluetooth Devices before starting a game. Inspect nes/nes.log for GStreamer or mixersink errors.

ROM does not appear:
  Confirm that the file has one of the supported extensions above and is somewhere under /mnt/us. Browse into its containing folder. Hidden files and symbolic links are intentionally omitted.

A ROM appears but fails to start:
  Inspect /mnt/us/nes/nes.log. Not all NES mappers, SNES enhancement chips, or cartridge variants are guaranteed to work.

UNINSTALL
---------
Delete /mnt/us/documents/NES Emulator.sh and /mnt/us/nes/. This does not modify Kindle system partitions or jailbreak files.
