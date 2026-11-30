#include "snes_core.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    const uint32_t *frame;
    unsigned width = 0, height = 0;
    size_t pitch = 0;
    char error[256];
    FILE *rom;
    uint64_t frame_ns;
    void *state_data;
    size_t state_size;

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
    if (snes_core_sample_rate() != 32040u) {
        fprintf(stderr, "unexpected SNES sample rate: %u\\n", snes_core_sample_rate());
        return 1;
    }
    snes_core_set_buttons(SNES_BUTTON_A);
    if (!snes_core_run_frame()) {
        fprintf(stderr, "SNES frame did not run\n");
        return 1;
    }
    frame = snes_core_get_frame(&width, &height, &pitch);
    if (!frame || width != 256 || height != 224 || pitch != 256u * 4u ||
        frame[0] != 0x00ff0000u || frame[1] != 1u) {
        fprintf(stderr, "SNES video/input bridge failed: frame=%ux%u pitch=%lu pixel=%08x\n",
                width, height, (unsigned long)pitch, frame ? frame[0] : 0u);
        return 1;
    }
    state_size = snes_core_serialize_size();
    state_data = malloc(state_size);
    if (!state_data || state_size != sizeof(uint32_t) ||
        snes_core_serialize(state_data, state_size) != 0) {
        fprintf(stderr, "SNES serialize failed\\n");
        free(state_data);
        return 1;
    }
    if (!snes_core_run_frame() ||
        snes_core_unserialize(state_data, state_size) != 0 ||
        !snes_core_run_frame()) {
        fprintf(stderr, "SNES unserialize failed\\n");
        free(state_data);
        return 1;
    }
    frame = snes_core_get_frame(&width, &height, &pitch);
    if (!frame || frame[1] != 2u) {
        fprintf(stderr, "SNES state did not restore frame counter: %u\\n", frame ? frame[1] : 0u);
        free(state_data);
        return 1;
    }
    free(state_data);
    snes_core_unload();
    remove("build/host/test.sfc");
    puts("SNES libretro bridge smoke test: PASS");
    return 0;
}
