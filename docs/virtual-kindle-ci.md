# Virtual Kindle CI

KindleHF's GitHub Actions workflow runs the ARMv7 frontend under **QEMU user-mode** with a virtual Kindle Basic 10th Gen device profile.

## What is emulated

- ARMv7 hard-float userspace execution through `qemu-arm`; the production ARM binary is cross-compiled against the Kindle firmware-derived sysroot, while QEMU runs it with the runner's newer armhf glibc/GTK2 runtime to avoid incompatibilities in Kindle's legacy dynamic loader
- A 600 × 800, 8-bit grayscale framebuffer
- FBInk calls through a deterministic test stub
- A synthetic evdev touchscreen fed through a FIFO
- GTK2 rendering through Xvfb

The workflow builds `dist/nes-virtual` with the same ARM compiler, Kindle GTK2 headers/sysroot, frontend sources, and libxnes sources as the production binary. For the QEMU execution stage it uses the ABI-compatible armhf GTK2 runtime installed on Ubuntu. It uses a mock libretro SNES core so the game loop and display settings can be exercised without copyrighted ROMs or nondeterministic emulator performance.

## What CI checks

1. The launcher Options page opens as an in-place GTK2 page, without the old GTK stock-icon modal dialog.
2. Keyboard-driven FPS adjustment followed by Apply persists the selected value.
3. Cancel discards a later uncommitted FPS change.
4. The in-game menu opens using synthetic touchscreen events.
5. In-game Display Settings opens, FPS can be adjusted, Apply persists it, and Cancel discards a later change.
6. The in-game menu remains responsive and can exit the game.

The workflow uploads the virtual ARM executable, mock SNES core, checksums, and test logs as build evidence.

## Important limitations

This is a **virtual device integration harness, not a complete Amazon Kindle OS emulator**. Kindle's proprietary kernel, e-ink controller, FBInk driver behavior, physical touchscreen calibration, power management, and actual e-ink ghosting are not emulated. QEMU validates ARM userspace execution and the application UI/input state machines against a deterministic device model; final validation still requires a physical Kindle Basic 10th Gen.
