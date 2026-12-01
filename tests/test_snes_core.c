#include "snes_core.h"

#include <stdio.h>

int main(int argc, char **argv) {
    const uint32_t *frame;
    unsigned width = 0, height = 0;
    size_t pitch = 0;
    char error[256];
    FILE *rom;
    uint64_t frame_ns, core_ns = 0, video_callback_ns = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: test_snes_core mock-core.so\n");
        return 2;
    }
    rom = fopen("build/host/test.sfc", "wb");
    if (!rom) return 2;
    fputs("synthetic SNES test image", rom);
    fclose(rom);

    if (snes_core_load(argv[1], "build/host/test.sfc", error, sizeof(error)) != 0) {
        fprintf(stderr, "SNES core load failed: %s\n", error);
        return 1;
    }
    frame_ns = snes_core_frame_time_ns();
    if (frame_ns < 16000000ULL || frame_ns > 17000000ULL) {
        fprintf(stderr, "unexpected frame period: %llu\n", (unsigned long long)frame_ns);
        return 1;
    }
    snes_core_set_buttons(SNES_BUTTON_A);
    if (!snes_core_run_frame()) {
        fprintf(stderr, "SNES frame did not run\n");
        return 1;
    }
    snes_core_get_last_timing(&core_ns, &video_callback_ns);
    if (video_callback_ns == 0) {
        fprintf(stderr, "SNES video callback timing was not recorded\n");
        return 1;
    }
    frame = snes_core_get_frame(&width, &height, &pitch);
    if (!frame || width != 256 || height != 224 || pitch != 256u * 4u ||
        frame[0] != 0x00ff0000u) {
        fprintf(stderr, "SNES video/input bridge failed: frame=%ux%u pitch=%lu pixel=%08x\n",
                width, height, (unsigned long)pitch, frame ? frame[0] : 0u);
        return 1;
    }
    snes_core_unload();
    remove("build/host/test.sfc");
    printf("SNES libretro bridge smoke test: PASS (core=%llu ns video-copy=%llu ns)\n",
           (unsigned long long)core_ns, (unsigned long long)video_callback_ns);
    return 0;
}
