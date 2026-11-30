#include "nes_state.h"

#include <stdlib.h>
#include <string.h>

static int make_portable(struct xnes_ctx_t *ctx, uint8_t *data) {
    size_t offset = 0;
    struct xnes_cpu_t *cpu;
    struct xnes_dma_t *dma;
    struct xnes_ppu_t *ppu;
    struct xnes_apu_t *apu;
    struct xnes_cartridge_t *cart;

    cpu = (struct xnes_cpu_t *)(data + offset); offset += sizeof(*cpu);
    dma = (struct xnes_dma_t *)(data + offset); offset += sizeof(*dma);
    ppu = (struct xnes_ppu_t *)(data + offset); offset += sizeof(*ppu);
    apu = (struct xnes_apu_t *)(data + offset); offset += sizeof(*apu);
    cart = (struct xnes_cartridge_t *)(data + offset);

    if ((ppu->front != ctx->ppu.front_buf && ppu->front != ctx->ppu.back_buf) ||
        (ppu->back != ctx->ppu.front_buf && ppu->back != ctx->ppu.back_buf))
        return -1;

    cpu->ctx = NULL;
    cpu->debugger = NULL;
    dma->ctx = NULL;
    ppu->ctx = NULL;
    ppu->front = (uint8_t *)(uintptr_t)(ppu->front == ctx->ppu.front_buf ? 1u : 2u);
    ppu->back = (uint8_t *)(uintptr_t)(ppu->back == ctx->ppu.front_buf ? 1u : 2u);
    apu->ctx = NULL;
    apu->dmc.ctx = NULL;
    apu->audio_data = NULL;
    apu->audio_callback = NULL;

    cart->ctx = NULL;
    cart->trainer = NULL;
    cart->prg_rom = NULL;
    cart->prg_ram = NULL;
    cart->prg_nvram = NULL;
    cart->chr_rom = NULL;
    cart->chr_ram = NULL;
    cart->chr_nvram = NULL;
    cart->mapper.cpu_read = NULL;
    cart->mapper.cpu_write = NULL;
    cart->mapper.ppu_read = NULL;
    cart->mapper.ppu_write = NULL;
    cart->mapper.apu_step = NULL;
    cart->mapper.ppu_step = NULL;
    return 0;
}

static int rebind_pointers(struct xnes_ctx_t *ctx, uint8_t *data) {
    size_t offset = 0;
    struct xnes_cpu_t *cpu;
    struct xnes_dma_t *dma;
    struct xnes_ppu_t *ppu;
    struct xnes_apu_t *apu;
    struct xnes_cartridge_t *cart;
    uintptr_t front_token, back_token;

    if (!ctx || !ctx->cartridge || !data) return -1;
    cpu = (struct xnes_cpu_t *)(data + offset); offset += sizeof(*cpu);
    dma = (struct xnes_dma_t *)(data + offset); offset += sizeof(*dma);
    ppu = (struct xnes_ppu_t *)(data + offset); offset += sizeof(*ppu);
    apu = (struct xnes_apu_t *)(data + offset); offset += sizeof(*apu);
    cart = (struct xnes_cartridge_t *)(data + offset);

    front_token = (uintptr_t)ppu->front;
    back_token = (uintptr_t)ppu->back;
    if ((front_token != 1u && front_token != 2u) ||
        (back_token != 1u && back_token != 2u)) return -1;

    cpu->ctx = ctx;
    cpu->debugger = ctx->cpu.debugger;
    dma->ctx = ctx;
    ppu->ctx = ctx;
    ppu->front = front_token == 1u ? ctx->ppu.front_buf : ctx->ppu.back_buf;
    ppu->back = back_token == 1u ? ctx->ppu.front_buf : ctx->ppu.back_buf;
    apu->ctx = ctx;
    apu->dmc.ctx = ctx;
    apu->audio_data = ctx->apu.audio_data;
    apu->audio_callback = ctx->apu.audio_callback;

    cart->ctx = ctx;
    cart->trainer = ctx->cartridge->trainer;
    cart->prg_rom = ctx->cartridge->prg_rom;
    cart->prg_ram = ctx->cartridge->prg_ram;
    cart->prg_nvram = ctx->cartridge->prg_nvram;
    cart->chr_rom = ctx->cartridge->chr_rom;
    cart->chr_ram = ctx->cartridge->chr_ram;
    cart->chr_nvram = ctx->cartridge->chr_nvram;
    cart->mapper.cpu_read = ctx->cartridge->mapper.cpu_read;
    cart->mapper.cpu_write = ctx->cartridge->mapper.cpu_write;
    cart->mapper.ppu_read = ctx->cartridge->mapper.ppu_read;
    cart->mapper.ppu_write = ctx->cartridge->mapper.ppu_write;
    cart->mapper.apu_step = ctx->cartridge->mapper.apu_step;
    cart->mapper.ppu_step = ctx->cartridge->mapper.ppu_step;
    return 0;
}

int nes_state_export(struct xnes_ctx_t *ctx, struct xnes_state_t *state,
                     uint8_t **data_out, size_t *size_out) {
    uint8_t *copy;
    if (data_out) *data_out = NULL;
    if (size_out) *size_out = 0;
    if (!ctx || !state || state->ctx != ctx || !state->buffer ||
        !state->length || !data_out || !size_out) return -1;

    xnes_state_push(state);
    copy = (uint8_t *)malloc(state->length);
    if (!copy) return -1;
    memcpy(copy, state->buffer, state->length);
    if (make_portable(ctx, copy) != 0) { free(copy); return -1; }
    *data_out = copy;
    *size_out = state->length;
    return 0;
}

int nes_state_import(struct xnes_ctx_t *ctx, struct xnes_state_t *state,
                     const uint8_t *data, size_t size) {
    if (!ctx || !state || state->ctx != ctx || !state->buffer ||
        !data || size != state->length) return -1;
    memcpy(state->buffer, data, size);
    if (rebind_pointers(ctx, state->buffer) != 0) return -1;
    state->in = 1;
    state->out = 0;
    xnes_state_pop(state);
    state->in = 0;
    state->out = 0;
    return 0;
}
