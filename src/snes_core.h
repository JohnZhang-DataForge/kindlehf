#ifndef KINDLEHF_SNES_CORE_H
#define KINDLEHF_SNES_CORE_H

#include <stddef.h>
#include <stdint.h>

/* Button bits follow the standard libretro SNES joypad order. */
enum {
    SNES_BUTTON_B      = 1u << 0,
    SNES_BUTTON_Y      = 1u << 1,
    SNES_BUTTON_SELECT = 1u << 2,
    SNES_BUTTON_START  = 1u << 3,
    SNES_BUTTON_UP     = 1u << 4,
    SNES_BUTTON_DOWN   = 1u << 5,
    SNES_BUTTON_LEFT   = 1u << 6,
    SNES_BUTTON_RIGHT  = 1u << 7,
    SNES_BUTTON_A      = 1u << 8,
    SNES_BUTTON_X      = 1u << 9,
    SNES_BUTTON_L      = 1u << 10,
    SNES_BUTTON_R      = 1u << 11
};

int snes_core_load(const char *core_path, const char *rom_path,
                   char *error, size_t error_size);
void snes_core_unload(void);
/* Battery-backed SRAM is restored at ROM load and saved on unload. */
int snes_core_run_frame(void);
/* Time spent in retro_run excluding video callback copying, and callback time. */
void snes_core_get_last_timing(uint64_t *core_ns, uint64_t *video_callback_ns);
void snes_core_set_buttons(uint16_t buttons);
const uint32_t *snes_core_get_frame(unsigned *width, unsigned *height,
                                    size_t *pitch_bytes);
uint64_t snes_core_frame_time_ns(void);

#endif
