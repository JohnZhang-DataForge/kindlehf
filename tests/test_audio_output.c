#include "audio_output.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(void) {
    int16_t stereo[4096 * 2];
    size_t i;

    if (audio_output_is_active()) {
        fprintf(stderr, "audio output unexpectedly active before start\n");
        return 1;
    }
    if (audio_output_start(0) == 0) {
        fprintf(stderr, "invalid sample rate was accepted\n");
        return 1;
    }
    if (setenv("KINDLEHF_AUDIO_TEST_SINK", "fakesink", 1) != 0) return 1;
    if (audio_output_start(44100) != 0) {
        fprintf(stderr, "could not start host GStreamer fakesink pipeline\n");
        return 1;
    }
    if (!audio_output_is_active()) {
        fprintf(stderr, "audio output did not become active\n");
        return 1;
    }

    for (i = 0; i < 4096; i++) {
        stereo[i * 2] = (int16_t)(i & 0x3fff);
        stereo[i * 2 + 1] = (int16_t)-(int)(i & 0x3fff);
    }
    for (i = 0; i < 300; i++) audio_output_write_mono_float(0.25f);
    audio_output_write_stereo_s16(stereo, 4096);
    usleep(100000);
    audio_output_poll();
    audio_output_stop();
    audio_output_stop();

    if (audio_output_is_active()) {
        fprintf(stderr, "audio output remained active after stop\n");
        return 1;
    }
    puts("Bluetooth audio output pipeline smoke test: PASS");
    return 0;
}
