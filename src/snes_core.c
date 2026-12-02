#define _FILE_OFFSET_BITS 64
#include "snes_core.h"

#include <dlfcn.h>
#include <errno.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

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
    void (*get_av_info)(struct retro_system_av_info *);
    void (*set_controller_port_device)(unsigned, unsigned);
    void *(*get_memory_data)(unsigned);
    size_t (*get_memory_size)(unsigned);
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
static uint64_t g_video_callback_ns_total;
static uint64_t g_last_core_ns, g_last_video_callback_ns;
static char g_save_path[1024];
static const char *snes_save_directory(void);

static uint64_t snes_monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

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
    uint64_t callback_start_ns;

    if (!data) return;
    callback_start_ns = snes_monotonic_ns();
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
    g_video_callback_ns_total += snes_monotonic_ns() - callback_start_ns;
}

static void snes_audio_sample(int16_t left, int16_t right) {
    (void)left;
    (void)right;
}

static size_t snes_audio_sample_batch(const int16_t *data, size_t frames) {
    (void)data;
    return frames; /* Audio output is intentionally disabled on this target. */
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
        if (data) { *(const char **)data = snes_save_directory(); return true; }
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
            *(unsigned *)data = 1u; /* RETRO_AV_ENABLE_VIDEO: keep video, suppress audio. */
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


static const char *snes_save_directory(void) {
    const char *override = getenv("KINDLEHF_SAVE_DIR");
    return (override && *override) ? override : SNES_SAVE_DIR;
}

static int make_save_path(const char *rom_path) {
    const char *base, *dot, *directory = snes_save_directory();
    char filename[192];
    size_t i, out = 0;
    if (!rom_path || !*rom_path) return -1;
    base = strrchr(rom_path, '/');
    base = base ? base + 1 : rom_path;
    dot = strrchr(base, '.');
    if (dot && dot != base) {
        size_t stem_len = (size_t)(dot - base);
        if (stem_len >= sizeof(filename)) stem_len = sizeof(filename) - 1;
        for (i = 0; i < stem_len && out + 1 < sizeof(filename); i++) {
            unsigned char ch = (unsigned char)base[i];
            filename[out++] = (isalnum(ch) || ch == '-' || ch == '_') ? (char)ch : '_';
        }
    } else {
        for (i = 0; base[i] && out + 1 < sizeof(filename); i++) {
            unsigned char ch = (unsigned char)base[i];
            filename[out++] = (isalnum(ch) || ch == '-' || ch == '_') ? (char)ch : '_';
        }
    }
    if (!out) filename[out++] = 'g';
    filename[out] = '\0';
    if (snprintf(g_save_path, sizeof(g_save_path), "%s/%s.srm", directory, filename) >= (int)sizeof(g_save_path)) {
        g_save_path[0] = '\0';
        return -1;
    }
    return 0;
}

static void load_save_ram(void) {
    void *memory;
    size_t memory_size, bytes_read;
    FILE *file;
    if (!g_core.game_loaded || !g_core.get_memory_data || !g_core.get_memory_size || !g_save_path[0]) return;
    memory_size = g_core.get_memory_size(RETRO_MEMORY_SAVE_RAM);
    memory = g_core.get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (!memory || !memory_size) {
        fprintf(stderr, "SNES: core reports no battery-backed save RAM\n");
        fflush(stderr);
        return;
    }
    file = fopen(g_save_path, "rb");
    if (!file) {
        if (errno != ENOENT) {
            fprintf(stderr, "SNES: cannot open save %s: %s\n", g_save_path, strerror(errno));
            fflush(stderr);
        }
        return;
    }
    bytes_read = fread(memory, 1, memory_size, file);
    if (ferror(file))
        fprintf(stderr, "SNES: error reading save %s: %s\n", g_save_path, strerror(errno));
    else
        fprintf(stderr, "SNES: loaded %lu/%lu save RAM bytes from %s\n",
                (unsigned long)bytes_read, (unsigned long)memory_size, g_save_path);
    fclose(file);
    fflush(stderr);
}

static void save_save_ram(void) {
    void *memory;
    size_t memory_size, bytes_written;
    FILE *file;
    const char *directory = snes_save_directory();
    if (!g_core.game_loaded || !g_core.get_memory_data || !g_core.get_memory_size || !g_save_path[0]) return;
    memory_size = g_core.get_memory_size(RETRO_MEMORY_SAVE_RAM);
    memory = g_core.get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (!memory || !memory_size) {
        fprintf(stderr, "SNES: no save RAM to write for current game\n");
        fflush(stderr);
        return;
    }
    if (mkdir(directory, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "SNES: cannot create save directory %s: %s\n", directory, strerror(errno));
        fflush(stderr);
        return;
    }
    file = fopen(g_save_path, "wb");
    if (!file) {
        fprintf(stderr, "SNES: cannot write save %s: %s\n", g_save_path, strerror(errno));
        fflush(stderr);
        return;
    }
    bytes_written = fwrite(memory, 1, memory_size, file);
    if (bytes_written != memory_size || fflush(file) != 0 || fsync(fileno(file)) != 0) {
        fprintf(stderr, "SNES: incomplete save %s (%lu/%lu bytes): %s\n",
                g_save_path, (unsigned long)bytes_written, (unsigned long)memory_size, strerror(errno));
    } else {
        fprintf(stderr, "SNES: saved %lu bytes to %s\n", (unsigned long)bytes_written, g_save_path);
    }
    if (fclose(file) != 0)
        fprintf(stderr, "SNES: close failed for save %s: %s\n", g_save_path, strerror(errno));
    fflush(stderr);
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
    LOAD_CORE_SYMBOL(get_av_info, "retro_get_system_av_info");
    LOAD_CORE_SYMBOL(set_controller_port_device, "retro_set_controller_port_device");
    LOAD_CORE_SYMBOL(get_memory_data, "retro_get_memory_data");
    LOAD_CORE_SYMBOL(get_memory_size, "retro_get_memory_size");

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
    if (make_save_path(rom_path) == 0) load_save_ram();
    else fprintf(stderr, "SNES: save path too long; battery saves disabled for %s\n", rom_path);

    memset(&av, 0, sizeof(av));
    g_core.get_av_info(&av);
    if (av.timing.fps >= 1.0 && av.timing.fps <= 120.0)
        g_frame_time_ns = (uint64_t)(1000000000.0 / av.timing.fps);
    else
        g_frame_time_ns = 16627700ULL;

    g_buttons = 0;
    g_frame_valid = 0;
    g_frame_width = g_frame_height = 0;
    g_frame_pitch = 0;
    g_video_callback_ns_total = 0;
    g_last_core_ns = g_last_video_callback_ns = 0;
    fprintf(stderr, "SNES: loaded %s (%lu bytes), fps=%.3f, frame=%lluns\n",
            rom_path, (unsigned long)rom_size, av.timing.fps,
            (unsigned long long)g_frame_time_ns);
    fflush(stderr);
    return 0;
}

void snes_core_unload(void) {
    save_save_ram();
    if (g_core.game_loaded && g_core.unload_game) g_core.unload_game();
    g_core.game_loaded = 0;
    if (g_core.initialized && g_core.deinit) g_core.deinit();
    g_core.initialized = 0;
    if (g_core.handle) dlclose(g_core.handle);
    memset(&g_core, 0, sizeof(g_core));
    g_save_path[0] = '\0';
    g_buttons = 0;
    g_frame_valid = 0;
    g_frame_width = g_frame_height = 0;
    g_frame_pitch = 0;
    g_frame_time_ns = 16627700ULL;
    g_video_callback_ns_total = 0;
    g_last_core_ns = g_last_video_callback_ns = 0;
}

int snes_core_run_frame(void) {
    uint64_t run_start_ns, callback_start_total, run_elapsed_ns;
    if (!g_core.handle || !g_core.game_loaded || !g_core.run) return 0;
    callback_start_total = g_video_callback_ns_total;
    run_start_ns = snes_monotonic_ns();
    g_core.run();
    run_elapsed_ns = snes_monotonic_ns() - run_start_ns;
    g_last_video_callback_ns = g_video_callback_ns_total - callback_start_total;
    g_last_core_ns = run_elapsed_ns > g_last_video_callback_ns ?
        run_elapsed_ns - g_last_video_callback_ns : 0;
    return 1;
}

void snes_core_get_last_timing(uint64_t *core_ns, uint64_t *video_callback_ns) {
    if (core_ns) *core_ns = g_last_core_ns;
    if (video_callback_ns) *video_callback_ns = g_last_video_callback_ns;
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
