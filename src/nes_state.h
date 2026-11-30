#ifndef KINDLEHF_NES_STATE_H
#define KINDLEHF_NES_STATE_H

#include <stddef.h>
#include <stdint.h>
#include <xnes.h>

int nes_state_export(struct xnes_ctx_t *ctx, struct xnes_state_t *state,
                     uint8_t **data_out, size_t *size_out);
int nes_state_import(struct xnes_ctx_t *ctx, struct xnes_state_t *state,
                     const uint8_t *data, size_t size);

#endif
