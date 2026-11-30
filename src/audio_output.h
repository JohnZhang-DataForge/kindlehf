#ifndef KINDLEHF_AUDIO_OUTPUT_H
#define KINDLEHF_AUDIO_OUTPUT_H

#include <stddef.h>
#include <stdint.h>

/*
 * Bluetooth audio output through the Kindle firmware's GStreamer mixersink.
 * Pair headphones or a speaker in Kindle Settings before enabling this path.
 */
int audio_output_start(unsigned input_sample_rate);
void audio_output_stop(void);
int audio_output_is_active(void);
void audio_output_poll(void);

/* NES emits mono float samples; SNES/libretro emits interleaved stereo S16. */
void audio_output_write_mono_float(float sample);
void audio_output_write_stereo_s16(const int16_t *samples, size_t frames);

#endif
