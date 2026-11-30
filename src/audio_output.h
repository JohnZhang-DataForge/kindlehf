#ifndef KINDLEHF_AUDIO_OUTPUT_H
#define KINDLEHF_AUDIO_OUTPUT_H

#include <stddef.h>
#include <stdint.h>

#define AUDIO_OUTPUT_NES_RATE 22050u

/* Audio is routed through the Kindle firmware's GStreamer mixersink. */
int audio_output_start(unsigned sample_rate, unsigned channels);
void audio_output_stop(void);
void audio_output_push_stereo(const int16_t *samples, size_t frames);
void audio_output_push_mono_float(void *unused, float sample);
void audio_output_nes_sample(void *unused, float sample);

#endif
