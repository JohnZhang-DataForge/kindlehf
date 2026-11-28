#ifndef KINDLEHF_SAVE_STATE_H
#define KINDLEHF_SAVE_STATE_H

#include <stddef.h>
#include <stdint.h>

#define KINDLEHF_SAVE_SLOT_COUNT 3u
#define KINDLEHF_SAVE_STATE_DIR "/mnt/us/nes/saves"

int save_state_build_path(const char *rom_path, uint32_t rom_crc,
                          unsigned slot, char *out, size_t out_size);
int save_state_crc32_file(const char *path, uint32_t *crc_out);
int save_state_write_file(const char *path, uint32_t system, unsigned slot,
                          uint32_t rom_crc, const void *payload,
                          size_t payload_size, char *error, size_t error_size);
int save_state_read_file(const char *path, uint32_t system, unsigned slot,
                         uint32_t rom_crc, size_t expected_size,
                         uint8_t **payload_out, size_t *payload_size_out,
                         char *error, size_t error_size);

#endif
