#define _FILE_OFFSET_BITS 64
#include "snes_core.h"
#include "audio_output.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libretro.h>

#define SNES_MAX_ROM_BYTES (64u * 1024u * 1024u)
#define SNES_MAX_WIDTH 512u
#define SNES_MAX_HEIGHT 478u
#define SNES_SYSTEM_DIR "/mnt/us/nes"
#define SNES_SAVE_DIR "/mnt/us/nes/saves"
#define SNES_CONTENT_DIR "/mnt/us"

typedef struct {
    void *handle;
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    unsigned (*api_version)(void);
    void (*init)(void);
    void (*deinit)(void);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void (*run)(void);
    size_t (*serialize_size)(void);
    bool (*serialize)(void *, size_t);
    bool (*unserialize)(const void *, size_t);
    void (*get_av_info)(struct retro_system_av_info *);
    void (*set_controller_port_device)(unsigned, unsigned);
    int initialized;
    int game_loaded;
    enum retro_pixel_format pixel_format;
} SnesCore;

static SnesCore g_core;
static uint16_t g_buttons;
static uint32_t g_frame[SNES_MAX_WIDTH * SNES_MAX_HEIGHT];
static unsigned g_frame_width, g_frame_height;
static size_t g_frame_pitch;
static int g_frame_valid;
static uint64_t g_frame_time_ns = 16627700ULL;
static unsigned g_sample_rate = 32000u;

static void set_error(char *error, size_t error_size, const char *format, ...) {
    va_list ap;
    if (!error || !error_size) return;
    va_start(ap, format);
    vsnprintf(error, error_size, format, ap);
    va_end(ap);
}

static void snes_log(enum retro_log_level level, const char *format, ...) {
    va_list ap;
    (void)level;
    fputs("SNES: ", stderr);
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
    fflush(stderr);
}

static void snes_video_refresh(const void *data, unsigned width,
                               unsigned height, size_t pitch) {
    unsigned x, y;
    size_t bytes_per_pixel;

    if (!data) return;
    if (!width || !height || width > SNES_MAX_WIDTH || height > SNES_MAX_HEIGHT) {
        fprintf(stderr, "SNES: rejected video frame dimensions %ux%u\n", width, height);
        fflush(stderr);
        return;
    }
    bytes_per_pixel = g_core.pixel_format == RETRO_PIXEL_FORMAT_XRGB8888 ? 4u : 2u;
    if (pitch < (size_t)width * bytes_per_pixel) {
        fprintf(stderr, "SNES: rejected short video pitch %lu for %ux%u\n",
                (unsigned long)pitch, width, height);
        fflush(stderr);
        return;
    }

    if (g_core.pixel_format == RETRO_PIXEL_FORMAT_XRGB8888) {
        const uint8_t *src = (const uint8_t *)data;
        for (y = 0; y < height; y++)
            memcpy(g_frame + (size_t)y * width, src + (size_t)y * pitch,
                   (size_t)width * sizeof(uint32_t));
    } else if (g_core.pixel_format == RETRO_PIXEL_FORMAT_RGB565) {
        const uint8_t *src = (const uint8_t *)data;
        for (y = 0; y < height; y++) {
            const uint16_t *row = (const uint16_t *)(src + (size_t)y * pitch);
            for (x = 0; x < width; x++) {
                uint16_t p = row[x];
                unsigned r = ((p >> 11) & 31u) * 255u / 31u;
                unsigned g = ((p >> 5) & 63u) * 255u / 63u;
                unsigned b = (p & 31u) * 255u / 31u;
                g_frame[(size_t)y * width + x] = (r << 16) | (g << 8) | b;
            }
        }
    } else {
        const uint8_t *src = (const uint8_t *)data;
        for (y = 0; y < height; y++) {
            const uint16_t *row = (const uint16_t *)(src + (size_t)y * pitch);
            for (x = 0; x < width; x++) {
                uint16_t p = row[x];
                unsigned r = ((p >> 10) & 31u) * 255u / 31u;
                unsigned g = ((p >> 5) & 31u) * 255u / 31u;
                unsigned b = (p & 31u) * 255u / 31u;
                g_frame[(size_t)y * width + x] = (r << 16) | (g << 8) | b;
            }
        }
    }
    g_frame_width = width;
    g_frame_height = height;
    g_frame_pitch = (size_t)width * sizeof(uint32_t);
    g_frame_valid = 1;
}

static void snes_audio_sample(int16_t left, int16_t right) {
    const int16_t frame[2] = { left, right };
    audio_output_write_stereo_s16(frame, 1);
}

static size_t snes_audio_sample_batch(const int16_t *data, size_t frames) {
    audio_output_write_stereo_s16(data, frames);
    return frames;
}

static void snes_input_poll(void) {
}

static int16_t snes_input_state(unsigned port, unsigned device,
                                unsigned index, unsigned id) {
    (void)index;
    if (port != 0 || (device & RETRO_DEVICE_MASK) != RETRO_DEVICE_JOYPAD)
        return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)g_buttons;
    if (id > RETRO_DEVICE_ID_JOYPAD_R) return 0;
    return (g_buttons & (uint16_t)(1u << id)) ? 1 : 0;
}

static bool snes_environment(unsigned command, void *data) {
    switch (command) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        if (data) {
            struct retro_log_callback *log = (struct retro_log_callback *)data;
            log->log = snes_log;
            return true;
        }
        return false;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        if (data) { *(const char **)data = SNES_SYSTEM_DIR; return true; }
        return false;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        if (data) { *(const char **)data = SNES_SAVE_DIR; return true; }
        return false;
    case RETRO_ENVIRONMENT_GET_CONTENT_DIRECTORY:
        if (data) { *(const char **)data = SNES_CONTENT_DIR; return true; }
        return false;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        enum retro_pixel_format requested;
        if (!data) return false;
        requested = *(const enum retro_pixel_format *)data;
        if (requested != RETRO_PIXEL_FORMAT_XRGB8888 &&
            requested != RETRO_PIXEL_FORMAT_RGB565 &&
            requested != RETRO_PIXEL_FORMAT_0RGB1555)
            return false;
        g_core.pixel_format = requested;
        return true;
    }
#ifdef RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE
    case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
        if (data) {
            *(unsigned *)data = 3u; /* RETRO_AV_ENABLE_VIDEO | RETRO_AV_ENABLE_AUDIO. */
            return true;
        }
        return false;
#endif
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        if (data) { *(bool *)data = true; return true; }
        return false;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        if (data) { *(bool *)data = false; return true; }
        return false;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
        if (data) ((struct retro_variable *)data)->value = NULL;
        return false;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    case RETRO_ENVIRONMENT_SET_ROTATION:
    case RETRO_ENVIRONMENT_SET_MESSAGE:
#ifdef RETRO_ENVIRONMENT_SET_CORE_OPTIONS
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
#endif
#ifdef RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
#endif
#ifdef RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
#endif
#ifdef RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
#endif
#ifdef RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
#endif
#ifdef RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS
    case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
#endif
        return true;
    default:
        return false;
    }
}

static int read_rom(const char *path, uint8_t **buffer, size_t *size,
                    char *error, size_t error_size) {
    FILE *file;
    long length;
    uint8_t *data;
    *buffer = NULL;
    *size = 0;
    file = fopen(path, "rb");
    if (!file) {
        set_error(error, error_size, "Cannot open SNES ROM: %s", strerror(errno));
        return -1;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) <= 0 ||
        (unsigned long)length > SNES_MAX_ROM_BYTES || fseek(file, 0, SEEK_SET) != 0) {
        set_error(error, error_size, "SNES ROM size is invalid or exceeds 64 MB.");
        fclose(file);
        return -1;
    }
    data = (uint8_t *)malloc((size_t)length);
    if (!data) {
        set_error(error, error_size, "Not enough memory to read this SNES ROM.");
        fclose(file);
        return -1;
    }
    if (fread(data, 1, (size_t)length, file) != (size_t)length) {
        set_error(error, error_size, "Could not read the complete SNES ROM.");
        free(data);
        fclose(file);
        return -1;
    }
    fclose(file);
    *buffer = data;
    *size = (size_t)length;
    return 0;
}

#define LOAD_CORE_SYMBOL(member, symbol_name) do { \
    void *symbol_address; \
    const char *symbol_error; \
    dlerror(); \
    symbol_address = dlsym(g_core.handle, symbol_name); \
    symbol_error = dlerror(); \
    if (symbol_error || !symbol_address) { \
        set_error(error, error_size, "SNES core is missing %s: %s", \
                  symbol_name, symbol_error ? symbol_error : "symbol not found"); \
        snes_core_unload(); \
        return -1; \
    } \
    memcpy(&g_core.member, &symbol_address, sizeof(symbol_address)); \
} while (0)

int snes_core_load(const char *core_path, const char *rom_path,
                   char *error, size_t error_size) {
    struct retro_game_info game;
    struct retro_system_av_info av;
    uint8_t *rom_data = NULL;
    size_t rom_size = 0;
    const char *load_error;

    if (error && error_size) error[0] = '\0';
    snes_core_unload();
    if (!core_path || !*core_path || !rom_path || !*rom_path) {
        set_error(error, error_size, "SNES core or ROM path is missing.");
        return -1;
    }
    if (read_rom(rom_path, &rom_data, &rom_size, error, error_size) != 0)
        return -1;

    dlerror();
    g_core.handle = dlopen(core_path, RTLD_NOW | RTLD_LOCAL);
    if (!g_core.handle) {
        load_error = dlerror();
        set_error(error, error_size, "Cannot load SNES core %s: %s",
                  core_path, load_error ? load_error : "dlopen failed");
        free(rom_data);
        return -1;
    }

    LOAD_CORE_SYMBOL(set_environment, "retro_set_environment");
    LOAD_CORE_SYMBOL(set_video_refresh, "retro_set_video_refresh");
    LOAD_CORE_SYMBOL(set_audio_sample, "retro_set_audio_sample");
    LOAD_CORE_SYMBOL(set_audio_sample_batch, "retro_set_audio_sample_batch");
    LOAD_CORE_SYMBOL(set_input_poll, "retro_set_input_poll");
    LOAD_CORE_SYMBOL(set_input_state, "retro_set_input_state");
    LOAD_CORE_SYMBOL(api_version, "retro_api_version");
    LOAD_CORE_SYMBOL(init, "retro_init");
    LOAD_CORE_SYMBOL(deinit, "retro_deinit");
    LOAD_CORE_SYMBOL(load_game, "retro_load_game");
    LOAD_CORE_SYMBOL(unload_game, "retro_unload_game");
    LOAD_CORE_SYMBOL(run, "retro_run");
    LOAD_CORE_SYMBOL(serialize_size, "retro_serialize_size");
    LOAD_CORE_SYMBOL(serialize, "retro_serialize");
    LOAD_CORE_SYMBOL(unserialize, "retro_unserialize");
    LOAD_CORE_SYMBOL(get_av_info, "retro_get_system_av_info");
    LOAD_CORE_SYMBOL(set_controller_port_device, "retro_set_controller_port_device");

    if (g_core.api_version() != RETRO_API_VERSION) {
        set_error(error, error_size, "SNES core API mismatch (expected %u, got %u).",
                  RETRO_API_VERSION, g_core.api_version());
        free(rom_data);
        snes_core_unload();
        return -1;
    }

    g_core.pixel_format = RETRO_PIXEL_FORMAT_XRGB8888;
    g_core.set_environment(snes_environment);
    g_core.set_video_refresh(snes_video_refresh);
    g_core.set_audio_sample(snes_audio_sample);
    g_core.set_audio_sample_batch(snes_audio_sample_batch);
    g_core.set_input_poll(snes_input_poll);
    g_core.set_input_state(snes_input_state);
    g_core.init();
    g_core.initialized = 1;
    g_core.set_controller_port_device(0, RETRO_DEVICE_JOYPAD);

    memset(&game, 0, sizeof(game));
    game.path = rom_path;
    game.data = rom_data;
    game.size = rom_size;
    if (!g_core.load_game(&game)) {
        set_error(error, error_size, "Snes9x rejected this ROM. Check the ROM format and file integrity.");
        free(rom_data);
        snes_core_unload();
        return -1;
    }
    free(rom_data);
    g_core.game_loaded = 1;

    memset(&av, 0, sizeof(av));
    g_core.get_av_info(&av);
    if (av.timing.fps >= 1.0 && av.timing.fps <= 120.0)
        g_frame_time_ns = (uint64_t)(1000000000.0 / av.timing.fps);
    else
        g_frame_time_ns = 16627700ULL;
    if (av.timing.sample_rate >= 8000.0 && av.timing.sample_rate <= 96000.0)
        g_sample_rate = (unsigned)(av.timing.sample_rate + 0.5);
    else
        g_sample_rate = 32000u;

    g_buttons = 0;
    g_frame_valid = 0;
    g_frame_width = g_frame_height = 0;
    g_frame_pitch = 0;
    fprintf(stderr, "SNES: loaded %s (%lu bytes), fps=%.3f, sample_rate=%u Hz, frame=%lluns\n",
            rom_path, (unsigned long)rom_size, av.timing.fps, g_sample_rate,
            (unsigned long long)g_frame_time_ns);
    fflush(stderr);
    return 0;
}

void snes_core_unload(void) {
    if (g_core.game_loaded && g_core.unload_game) g_core.unload_game();
    g_core.game_loaded = 0;
    if (g_core.initialized && g_core.deinit) g_core.deinit();
    g_core.initialized = 0;
    if (g_core.handle) dlclose(g_core.handle);
    memset(&g_core, 0, sizeof(g_core));
    g_buttons = 0;
    g_frame_valid = 0;
    g_frame_width = g_frame_height = 0;
    g_frame_pitch = 0;
    g_frame_time_ns = 16627700ULL;
    g_sample_rate = 32000u;
}

int snes_core_run_frame(void) {
    if (!g_core.handle || !g_core.game_loaded || !g_core.run) return 0;
    g_core.run();
    return 1;
}

void snes_core_set_buttons(uint16_t buttons) {
    g_buttons = buttons;
}

const uint32_t *snes_core_get_frame(unsigned *width, unsigned *height,
                                    size_t *pitch_bytes) {
    if (!g_frame_valid) return NULL;
    if (width) *width = g_frame_width;
    if (height) *height = g_frame_height;
    if (pitch_bytes) *pitch_bytes = g_frame_pitch;
    return g_frame;
}

uint64_t snes_core_frame_time_ns(void) {
    return g_frame_time_ns;
}

unsigned snes_core_sample_rate(void) {
    return g_sample_rate;
}

int snes_core_serialize_size(size_t *size_out) {
    size_t size;
    if (!size_out || !g_core.game_loaded || !g_core.serialize_size) return -1;
    size = g_core.serialize_size();
    if (!size || size > 64u * 1024u * 1024u) return -1;
    *size_out = size;
    return 0;
}

int snes_core_serialize(void *data, size_t size) {
    size_t required;
    if (!data || snes_core_serialize_size(&required) != 0 || size != required ||
        !g_core.serialize) return -1;
    return g_core.serialize(data, size) ? 0 : -1;
}

int snes_core_unserialize(const void *data, size_t size) {
    size_t required;
    if (!data || snes_core_serialize_size(&required) != 0 || size != required ||
        !g_core.unserialize) return -1;
    g_buttons = 0;
    return g_core.unserialize(data, size) ? 0 : -1;
}
