#ifndef NES_FRAMEBUFFER_BLIT_H
#define NES_FRAMEBUFFER_BLIT_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t (*nes_rgb_pixel_reader)(void *context,
                                         unsigned source_x,
                                         unsigned source_y);

/* Render an RGB888 pixel source into a tightly packed 8-bit grayscale image.
 * scale=1 renders every output pixel; larger values sample one pixel per
 * scale x scale block and replicate it, trading detail for less CPU work.
 * Dithering is optional and uses a 4x4 Bayer threshold matrix.
 */
int nes_render_gray8_scaled(uint8_t *destination,
                            int destination_width, int destination_height,
                            unsigned source_width, unsigned source_height,
                            unsigned scale, int dither,
                            nes_rgb_pixel_reader read_pixel, void *context);

/* Copy an 8-bit grayscale rectangle into a mapped 8-bpp framebuffer.
 * The source buffer is tightly packed; framebuffer rows may be padded.
 * x/y offsets account for framebuffer virtual offsets and FBInk view origin.
 * Set invert when the framebuffer uses inverted 8-bit grayscale.
 */
int nes_blit_gray8(uint8_t *framebuffer, size_t framebuffer_size,
                   uint32_t stride, uint32_t x_offset, uint32_t y_offset,
                   uint32_t screen_width, uint32_t screen_height,
                   const uint8_t *source, int source_width, int source_height,
                   int destination_x, int destination_y, int invert);

#endif
