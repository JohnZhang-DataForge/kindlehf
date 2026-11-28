KindleHF save states
====================

Save states are written here by the emulator:

  /mnt/us/nes/saves/

The in-game MENU offers three persistent slots per ROM:
- SAVE STATE SLOT
- LOAD STATE SLOT
- CHANGE SLOT (1/3, 2/3, 3/3)

Tap CHANGE SLOT to cycle through slots 1, 2, and 3. Save-state filenames
include a sanitized ROM name and the ROM CRC32, so different ROM contents
do not silently share a slot. Files have a versioned header and payload
checksum. Incomplete writes are committed atomically.

NES snapshots rebind runtime pointers when loaded, instead of restoring
process-specific memory addresses. SNES snapshots use Snes9x/libretro
serialization. A save state is only accepted for the same ROM, system,
slot, and core state size.

These are emulator save states, not battery-backed SRAM saves. Battery
save persistence is a separate feature and is not implied by this folder.
