#include "framebuffer_blit.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

int nes_blit_gray8(uint8_t *framebuffer, size_t framebuffer_size,
                   uint32_t stride, uint32_t x_offset, uint32_t y_offset,
                   uint32_t screen_width, uint32_t screen_height,
                   const uint8_t *source, int source_width, int source_height,
                   int destination_x, int destination_y, int invert) {
    int64_t left, top, right, bottom;
    int x, y;

    if (!framebuffer || !source || source_width <= 0 || source_height <= 0 ||
        stride == 0 || screen_width == 0 || screen_height == 0 ||
        (uint64_t)x_offset + screen_width > stride) {
        errno = EINVAL;
        return -1;
    }

    left = destination_x < 0 ? 0 : destination_x;
    top = destination_y < 0 ? 0 : destination_y;
    right = (int64_t)destination_x + source_width;
    bottom = (int64_t)destination_y + source_height;
    if (right > screen_width) right = screen_width;
    if (bottom > screen_height) bottom = screen_height;
    if (left >= right || top >= bottom) return 0;

    for (y = (int)top; y < (int)bottom; y++) {
        size_t dst_offset = ((size_t)y + y_offset) * stride +
                            (size_t)left + x_offset;
        size_t src_offset = (size_t)(y - destination_y) * (size_t)source_width +
                            (size_t)(left - destination_x);
        size_t width = (size_t)(right - left);
        size_t x_bytes;

        if (dst_offset > framebuffer_size || width > framebuffer_size - dst_offset) {
            errno = ERANGE;
            return -1;
        }
        for (x_bytes = 0; x_bytes < width; x_bytes++) {
            uint8_t pixel = source[src_offset + x_bytes];
            framebuffer[dst_offset + x_bytes] = invert ? (uint8_t)(255u - pixel) : pixel;
        }
    }
    return 0;
}

int nes_render_gray8_scaled(uint8_t *destination,
                            int destination_width, int destination_height,
                            unsigned source_width, unsigned source_height,
                            unsigned scale, int dither,
                            nes_rgb_pixel_reader read_pixel, void *context) {
    static const uint8_t bayer[4][4] = {
        {0, 8, 2, 10}, {12, 4, 14, 6},
        {3, 11, 1, 9}, {15, 7, 13, 5}
    };
    int y, x;

    if (!destination || destination_width <= 0 || destination_height <= 0 ||
        !source_width || !source_height || !read_pixel ||
        scale == 0 || scale > 8) {
        errno = EINVAL;
        return -1;
    }

    for (y = 0; y < destination_height; y += (int)scale) {
        int block_height = destination_height - y;
        unsigned sample_y;
        if (block_height > (int)scale) block_height = (int)scale;
        sample_y = (unsigned)(((uint64_t)(y + block_height / 2) *
                               source_height) / (unsigned)destination_height);
        if (sample_y >= source_height) sample_y = source_height - 1u;

        for (x = 0; x < destination_width; x += (int)scale) {
            int block_width = destination_width - x;
            unsigned sample_x;
            uint32_t pixel;
            unsigned red, green, blue, gray;
            uint8_t output;
            int row;

            if (block_width > (int)scale) block_width = (int)scale;
            sample_x = (unsigned)(((uint64_t)(x + block_width / 2) *
                                   source_width) / (unsigned)destination_width);
            if (sample_x >= source_width) sample_x = source_width - 1u;

            pixel = read_pixel(context, sample_x, sample_y);
            red = (pixel >> 16) & 255u;
            green = (pixel >> 8) & 255u;
            blue = pixel & 255u;
            gray = (red * 30u + green * 59u + blue * 11u) / 100u;
            if (dither) {
                unsigned threshold = (unsigned)bayer[y & 3][x & 3] * 16u + 8u;
                output = gray > threshold ? 255u : 0u;
            } else {
                output = gray >= 128u ? 255u : 0u;
            }

            if (block_width == 1 && block_height == 1) {
                destination[(size_t)y * (size_t)destination_width + (size_t)x] = output;
            } else {
                for (row = 0; row < block_height; row++) {
                    memset(destination + (size_t)(y + row) *
                           (size_t)destination_width + (size_t)x,
                           output, (size_t)block_width);
                }
            }
        }
    }
    return 0;
}
