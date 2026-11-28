#include "save_state.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
    char path[] = "/tmp/kindlehf-state-test-XXXXXX";
    char generated[256];
    char error[192];
    int fd = mkstemp(path);
    const uint8_t original[] = {0, 1, 2, 3, 0xfe, 0xff, 42};
    uint8_t *loaded = NULL;
    size_t loaded_size = 0;
    uint32_t crc = 0;

    CHECK(fd >= 0);
    close(fd);
    CHECK(save_state_build_path("/roms/My Game.nes", 0x12345678u, 2,
                                generated, sizeof(generated)) == 0);
    CHECK(strstr(generated, "My_Game-12345678-slot2.khs") != NULL);
    CHECK(save_state_write_file(path, 1u, 2u, 0x12345678u,
                                original, sizeof(original), error, sizeof(error)) == 0);
    CHECK(save_state_read_file(path, 1u, 2u, 0x12345678u, sizeof(original),
                               &loaded, &loaded_size, error, sizeof(error)) == 0);
    CHECK(loaded_size == sizeof(original));
    CHECK(memcmp(loaded, original, sizeof(original)) == 0);
    free(loaded);
    loaded = NULL;

    CHECK(save_state_read_file(path, 1u, 2u, 0x87654321u, sizeof(original),
                               &loaded, &loaded_size, error, sizeof(error)) != 0);
    CHECK(loaded == NULL);
    CHECK(save_state_read_file(path, 2u, 2u, 0x12345678u, sizeof(original),
                               &loaded, &loaded_size, error, sizeof(error)) != 0);
    CHECK(save_state_read_file(path, 1u, 1u, 0x12345678u, sizeof(original),
                               &loaded, &loaded_size, error, sizeof(error)) != 0);

    fd = open(path, O_WRONLY);
    CHECK(fd >= 0);
    {
        uint8_t corrupt = 0x99;
        CHECK(pwrite(fd, &corrupt, 1, 32) == 1);
    }
    close(fd);
    CHECK(save_state_read_file(path, 1u, 2u, 0x12345678u, sizeof(original),
                               &loaded, &loaded_size, error, sizeof(error)) != 0);
    CHECK(loaded == NULL);

    CHECK(save_state_crc32_file(path, &crc) == 0);
    unlink(path);
    puts("Save-state file format, slot/game validation, and corruption checks: PASS");
    return 0;
}
