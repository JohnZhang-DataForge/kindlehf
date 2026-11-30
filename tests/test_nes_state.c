#include "nes_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <xnes.h>

static void test_audio(void *data, float sample) {
    (void)data;
    (void)sample;
}

int main(int argc, char **argv) {
    FILE *file;
    long length;
    uint8_t *rom, *snapshot = NULL;
    size_t snapshot_size = 0;
    struct xnes_ctx_t *ctx;
    struct xnes_state_t *state;
    uint64_t saved_cycles;

    if (argc != 2) return 2;
    file = fopen(argv[1], "rb");
    if (!file || fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) < 16 || fseek(file, 0, SEEK_SET) != 0) return 2;
    rom = (uint8_t *)malloc((size_t)length);
    if (!rom || fread(rom, 1, (size_t)length, file) != (size_t)length) return 2;
    fclose(file);

    ctx = xnes_ctx_alloc(rom, (size_t)length);
    free(rom);
    if (!ctx) return 1;
    xnes_set_speed(ctx, 1.0f);
    xnes_set_audio(ctx, NULL, test_audio, 44100);
    state = xnes_state_alloc(ctx, 1);
    if (!state) { xnes_ctx_free(ctx); return 1; }

    if (xnes_step_frame(ctx) == 0) return 1;
    saved_cycles = ctx->cpu.cycles;
    if (nes_state_export(ctx, state, &snapshot, &snapshot_size) != 0 ||
        !snapshot || snapshot_size != state->length) {
        fprintf(stderr, "NES state export failed\n");
        return 1;
    }
    if (xnes_step_frame(ctx) == 0 || ctx->cpu.cycles == saved_cycles) {
        fprintf(stderr, "NES test frame did not advance\n");
        return 1;
    }
    if (nes_state_import(ctx, state, snapshot, snapshot_size) != 0 ||
        ctx->cpu.cycles != saved_cycles) {
        fprintf(stderr, "NES state did not restore CPU cycle count\n");
        return 1;
    }
    if (ctx->cpu.ctx != ctx || ctx->dma.ctx != ctx || ctx->ppu.ctx != ctx ||
        ctx->apu.ctx != ctx || ctx->apu.dmc.ctx != ctx ||
        ctx->apu.audio_callback != test_audio ||
        (ctx->ppu.front != ctx->ppu.front_buf && ctx->ppu.front != ctx->ppu.back_buf) ||
        (ctx->ppu.back != ctx->ppu.front_buf && ctx->ppu.back != ctx->ppu.back_buf) ||
        ctx->cartridge->ctx != ctx || !ctx->cartridge->prg_rom ||
        !ctx->cartridge->mapper.cpu_read) {
        fprintf(stderr, "NES state pointer rebinding failed\n");
        return 1;
    }
    if (xnes_step_frame(ctx) == 0) {
        fprintf(stderr, "NES core failed after restoring a portable snapshot\n");
        return 1;
    }

    free(snapshot);
    xnes_state_free(state);
    xnes_ctx_free(ctx);
    puts("NES portable save-state round trip and pointer rebinding: PASS");
    return 0;
}
