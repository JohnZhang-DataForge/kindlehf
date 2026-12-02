#include "snes_core.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dlfcn.h>

int main(int argc, char **argv) {
    const uint32_t *frame;
    unsigned width = 0, height = 0;
    size_t pitch = 0;
    char error[256];
    FILE *rom;
    uint64_t frame_ns, core_ns = 0, video_callback_ns = 0;
    void *mock_handle;
    uint8_t (*mock_get_sram)(void);
    void (*mock_set_sram)(uint8_t);
    FILE *save_file;
    int saved_byte;

    if (argc != 2) {
        fprintf(stderr, "usage: test_snes_core mock-core.so\n");
        return 2;
    }
    rom = fopen("build/host/test.sfc", "wb");
    if (!rom) return 2;
    fputs("synthetic SNES test image", rom);
    fclose(rom);

    mkdir("build/host/saves", 0755);
    setenv("KINDLEHF_SAVE_DIR", "build/host/saves", 1);
    save_file = fopen("build/host/saves/test.srm", "wb");
    if (!save_file) return 2;
    fputc(0x3c, save_file);
    fclose(save_file);
    mock_handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!mock_handle) return 2;
    *(void **)(&mock_get_sram) = dlsym(mock_handle, "mock_get_sram_first_byte");
    *(void **)(&mock_set_sram) = dlsym(mock_handle, "mock_set_sram_first_byte");
    if (!mock_get_sram || !mock_set_sram) return 2;

    if (snes_core_load(argv[1], "build/host/test.sfc", error, sizeof(error)) != 0) {
        fprintf(stderr, "SNES core load failed: %s\n", error);
        return 1;
    }
    if (mock_get_sram() != 0x3c) {
        fprintf(stderr, "SNES battery SRAM was not restored from disk: %02x\n", mock_get_sram());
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
    mock_set_sram(0x5a);
    snes_core_unload();
    save_file = fopen("build/host/saves/test.srm", "rb");
    if (!save_file) return 1;
    saved_byte = fgetc(save_file);
    fclose(save_file);
    if (saved_byte != 0x5a) {
        fprintf(stderr, "SNES battery SRAM was not written to disk: %02x\n", saved_byte);
        return 1;
    }
    dlclose(mock_handle);
    remove("build/host/saves/test.srm");
    rmdir("build/host/saves");
    remove("build/host/test.sfc");
    printf("SNES libretro bridge + SRAM persistence test: PASS (core=%llu ns video-copy=%llu ns)\n",
           (unsigned long long)core_ns, (unsigned long long)video_callback_ns);
    return 0;
}
