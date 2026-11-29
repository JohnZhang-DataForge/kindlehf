#include "framebuffer_blit.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint8_t fb[20u * 12u];
    const uint8_t src[] = {
        0, 1, 2, 3,
        4, 5, 6, 7,
        8, 9, 10, 11
    };

    memset(fb, 0x5a, sizeof(fb));
    assert(nes_blit_gray8(fb, sizeof(fb), 20, 2, 1, 16, 10,
                          src, 4, 3, 3, 2, 0) == 0);
    assert(fb[3u * 20u + 5u] == 0);
    assert(fb[3u * 20u + 8u] == 3);
    assert(fb[4u * 20u + 5u] == 4);
    assert(fb[5u * 20u + 8u] == 11);
    assert(fb[3u * 20u + 4u] == 0x5a); /* left margin untouched */
    assert(fb[3u * 20u + 9u] == 0x5a); /* right margin untouched */
    assert(fb[2u * 20u + 5u] == 0x5a); /* row above untouched */

    memset(fb, 0x5a, sizeof(fb));
    assert(nes_blit_gray8(fb, sizeof(fb), 20, 2, 1, 16, 10,
                          src, 4, 3, -2, -1, 0) == 0);
    assert(fb[1u * 20u + 2u] == 6);
    assert(fb[2u * 20u + 2u] == 10);

    memset(fb, 0, sizeof(fb));
    assert(nes_blit_gray8(fb, sizeof(fb), 20, 2, 1, 16, 10,
                          src, 4, 3, 0, 0, 1) == 0);
    assert(fb[1u * 20u + 2u] == 255);
    assert(fb[1u * 20u + 5u] == 252);

    errno = 0;
    assert(nes_blit_gray8(fb, sizeof(fb), 10, 8, 0, 4, 4,
                          src, 4, 3, 0, 0, 0) == -1);
    assert(errno == EINVAL);

    errno = 0;
    assert(nes_blit_gray8(fb, 10, 20, 0, 0, 16, 10,
                          src, 4, 3, 0, 0, 0) == -1);
    assert(errno == ERANGE);


    {
        uint8_t scaled[8u * 8u];
        unsigned reads = 0;
        unsigned yy, xx;
        struct PixelSource { unsigned *reads; } source = { &reads };
        uint32_t read_test_pixel(void *opaque, unsigned sx, unsigned sy) {
            struct PixelSource *state = (struct PixelSource *)opaque;
            (void)sy;
            (*state->reads)++;
            return sx >= 4u ? 0x00ffffffu : 0x00000000u;
        }

        memset(scaled, 0x5a, sizeof(scaled));
        assert(nes_render_gray8_scaled(scaled, 8, 8, 8, 8, 2, 0,
                                       read_test_pixel, &source) == 0);
        assert(reads == 16u); /* one source read per 2x2 destination block */
        for (yy = 0; yy < 8; yy++) {
            for (xx = 0; xx < 8; xx++) {
                assert(scaled[yy * 8u + xx] == (xx < 4u ? 0u : 255u));
            }
        }

        reads = 0;
        assert(nes_render_gray8_scaled(scaled, 8, 8, 8, 8, 4, 0,
                                       read_test_pixel, &source) == 0);
        assert(reads == 4u); /* 16x fewer source reads than full resolution */
        for (yy = 0; yy < 8; yy++) {
            for (xx = 0; xx < 8; xx++) {
                assert(scaled[yy * 8u + xx] == (xx < 4u ? 0u : 255u));
            }
        }

        errno = 0;
        assert(nes_render_gray8_scaled(scaled, 8, 8, 8, 8, 0, 0,
                                       read_test_pixel, &source) == -1);
        assert(errno == EINVAL);
    }

    {
        uint8_t dithered[16];
        unsigned reads = 0;
        struct PixelSource { unsigned *reads; } source = { &reads };
        uint32_t gray_pixel(void *opaque, unsigned sx, unsigned sy) {
            struct PixelSource *state = (struct PixelSource *)opaque;
            (void)sx; (void)sy;
            (*state->reads)++;
            return 0x00808080u;
        }
        unsigned black = 0, white = 0, i;
        assert(nes_render_gray8_scaled(dithered, 4, 4, 4, 4, 1, 1,
                                       gray_pixel, &source) == 0);
        assert(reads == 16u);
        for (i = 0; i < sizeof(dithered); i++) {
            if (dithered[i] == 0u) black++;
            else if (dithered[i] == 255u) white++;
        }
        assert(black > 0u && white > 0u);
    }

    puts("PASS: direct 8-bpp framebuffer blit, stride, offsets, clipping, inversion and bounds");
    return 0;
}
