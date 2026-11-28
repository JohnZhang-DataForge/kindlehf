#include "audio_output.h"

#include <stdint.h>
#include <stdio.h>

int main(void) {
    int16_t stereo[4] = {0, 0, 1200, -1200};

    if (audio_output_is_active()) {
        fprintf(stderr, "audio output unexpectedly active before start\n");
        return 1;
    }
    if (audio_output_start(0) == 0) {
        fprintf(stderr, "invalid sample rate was accepted\n");
        return 1;
    }
    audio_output_write_mono_float(0.25f);
    audio_output_write_stereo_s16(stereo, 2);
    audio_output_poll();
    audio_output_stop();
    audio_output_stop();

    if (audio_output_is_active()) {
        fprintf(stderr, "audio output remained active after stop\n");
        return 1;
    }
    puts("Bluetooth audio output API smoke test: PASS");
    return 0;
}
