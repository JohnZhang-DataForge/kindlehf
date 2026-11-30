#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <libretro.h>

static retro_environment_t environment_cb;
static retro_video_refresh_t video_cb;
static retro_input_state_t input_cb;
static uint32_t frame[256 * 224];
static uint32_t state_counter;

void retro_set_environment(retro_environment_t cb) { environment_cb = cb; }
void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { (void)cb; }
void retro_set_input_poll(retro_input_poll_t cb) { (void)cb; }
void retro_set_input_state(retro_input_state_t cb) { input_cb = cb; }
unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_init(void) {
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (environment_cb) environment_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
}
void retro_deinit(void) {}
bool retro_load_game(const struct retro_game_info *game) {
    return game && game->path && game->data && game->size > 0;
}
void retro_unload_game(void) { state_counter = 0; }
size_t retro_serialize_size(void) { return sizeof(state_counter); }
bool retro_serialize(void *data, size_t size) {
    if (!data || size < sizeof(state_counter)) return false;
    memcpy(data, &state_counter, sizeof(state_counter));
    return true;
}
bool retro_unserialize(const void *data, size_t size) {
    if (!data || size != sizeof(state_counter)) return false;
    memcpy(&state_counter, data, sizeof(state_counter));
    return true;
}
void retro_set_controller_port_device(unsigned port, unsigned device) { (void)port; (void)device; }
void retro_get_system_av_info(struct retro_system_av_info *info) {
    memset(info, 0, sizeof(*info));
    info->geometry.base_width = 256;
    info->geometry.base_height = 224;
    info->geometry.max_width = 512;
    info->geometry.max_height = 478;
    info->geometry.aspect_ratio = 8.0f / 7.0f;
    info->timing.fps = 60.0988118623;
    info->timing.sample_rate = 32040.0;
}
void retro_run(void) {
    state_counter++;
    memset(frame, 0, sizeof(frame));
    frame[0] = (input_cb && input_cb(0, RETRO_DEVICE_JOYPAD, 0,
                                     RETRO_DEVICE_ID_JOYPAD_A)) ?
               0x00ff0000u : 0x00112233u;
    frame[1] = state_counter;
    if (video_cb) video_cb(frame, 256, 224, 256 * sizeof(uint32_t));
}
