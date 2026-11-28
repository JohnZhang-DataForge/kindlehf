#define _GNU_SOURCE
#include "audio_output.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define AUDIO_QUEUE_BYTES (512u * 1024u)
#define AUDIO_WRITE_CHUNK 8192u
#define AUDIO_BATCH_FRAMES 256u
#define GST_MESSAGE_ERROR (1u << 1)
#define GST_STATE_NULL 1
#define GST_STATE_PLAYING 4
#define GST_STATE_CHANGE_FAILURE 0

typedef void (*fn_gst_init)(int *, char ***);
typedef void *(*fn_gst_parse_launch)(const char *, void **);
typedef int (*fn_gst_element_set_state)(void *, int);
typedef void *(*fn_gst_element_get_bus)(void *);
typedef void *(*fn_gst_bus_poll)(void *, unsigned, uint64_t);
typedef void (*fn_gst_message_unref)(void *);
typedef void (*fn_gst_object_unref)(void *);
typedef void (*fn_gst_message_parse_error)(void *, void **, char **);
typedef void (*fn_g_error_free)(void *);
typedef void (*fn_g_free)(void *);

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ready = PTHREAD_COND_INITIALIZER;
static uint8_t g_queue[AUDIO_QUEUE_BYTES];
static size_t g_read_pos, g_write_pos, g_used;
static int g_active, g_stopping, g_failed;
static pthread_t g_writer;
static int g_writer_started;
static char g_fifo_path[128];
static int g_fifo_fd = -1;
static unsigned g_input_rate;
static int16_t g_mono_batch[AUDIO_BATCH_FRAMES * 2u];
static size_t g_mono_frames;

static void *g_gst_handle;
static void *g_glib_handle;
static void *g_pipeline;
static void *g_bus;
static int g_gst_version;
static fn_gst_init gst_init_fn;
static fn_gst_parse_launch gst_parse_launch_fn;
static fn_gst_element_set_state gst_element_set_state_fn;
static fn_gst_element_get_bus gst_element_get_bus_fn;
static fn_gst_bus_poll gst_bus_poll_fn;
static fn_gst_message_unref gst_message_unref_fn;
static fn_gst_object_unref gst_object_unref_fn;
static fn_gst_message_parse_error gst_message_parse_error_fn;
static fn_g_error_free g_error_free_fn;
static fn_g_free g_free_fn;

static void log_message(const char *message) {
    fprintf(stderr, "KindleHF audio: %s\n", message);
    fflush(stderr);
}

static void free_parse_error(void *error, char *debug) {
    if (error && g_error_free_fn) g_error_free_fn(error);
    if (debug && g_free_fn) g_free_fn(debug);
}

static void release_gstreamer_pipeline(void) {
    if (g_pipeline && gst_element_set_state_fn)
        gst_element_set_state_fn(g_pipeline, GST_STATE_NULL);
    if (g_bus && gst_object_unref_fn) gst_object_unref_fn(g_bus);
    if (g_pipeline && gst_object_unref_fn) gst_object_unref_fn(g_pipeline);
    g_bus = NULL;
    g_pipeline = NULL;
}

/* GStreamer is initialized once and kept loaded for the process lifetime.
 * Repeated dlclose/reload cycles after gst_init are not safe on all firmware
 * builds, so stopping a game only tears down its pipeline. */
static void close_gstreamer_library(void) {
    release_gstreamer_pipeline();
    if (g_glib_handle) dlclose(g_glib_handle);
    if (g_gst_handle) dlclose(g_gst_handle);
    g_glib_handle = NULL;
    g_gst_handle = NULL;
    g_gst_version = 0;
    gst_init_fn = NULL;
    gst_parse_launch_fn = NULL;
    gst_element_set_state_fn = NULL;
    gst_element_get_bus_fn = NULL;
    gst_bus_poll_fn = NULL;
    gst_message_unref_fn = NULL;
    gst_object_unref_fn = NULL;
    gst_message_parse_error_fn = NULL;
    g_error_free_fn = NULL;
    g_free_fn = NULL;
}

static int bind_gstreamer(const char *library, int version) {
    if (g_gst_handle) return 0;
    g_gst_handle = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!g_gst_handle) return -1;

#define LOAD_GST(member, symbol) do { \
    *(void **)(&member) = dlsym(g_gst_handle, symbol); \
    if (!(member)) { close_gstreamer_library(); return -1; } \
} while (0)

    LOAD_GST(gst_init_fn, "gst_init");
    LOAD_GST(gst_parse_launch_fn, "gst_parse_launch");
    LOAD_GST(gst_element_set_state_fn, "gst_element_set_state");
    LOAD_GST(gst_element_get_bus_fn, "gst_element_get_bus");
    LOAD_GST(gst_bus_poll_fn, "gst_bus_poll");
    LOAD_GST(gst_message_unref_fn, "gst_message_unref");
    LOAD_GST(gst_object_unref_fn, "gst_object_unref");
    *(void **)(&gst_message_parse_error_fn) = dlsym(g_gst_handle, "gst_message_parse_error");
    g_gst_version = version;

    g_glib_handle = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (g_glib_handle) {
        *(void **)(&g_error_free_fn) = dlsym(g_glib_handle, "g_error_free");
        *(void **)(&g_free_fn) = dlsym(g_glib_handle, "g_free");
    }
#undef LOAD_GST
    gst_init_fn(NULL, NULL);
    return 0;
}

static int create_pipeline(unsigned input_rate) {
    const char *libraries[] = {
        "libgstreamer-0.10.so.0",
        "/usr/lib/libgstreamer-0.10.so.0",
        "libgstreamer-1.0.so.0",
        "/usr/lib/libgstreamer-1.0.so.0",
        NULL
    };
    const int versions[] = {10, 10, 1, 1};
    char pipeline_text[1024];
    const char *sink_name = "mixersink";
    const char *test_sink = getenv("KINDLEHF_AUDIO_TEST_SINK");
    unsigned i;

    if (test_sink && strcmp(test_sink, "fakesink") == 0)
        sink_name = "fakesink";

    if (!g_gst_handle) {
        for (i = 0; libraries[i]; i++) {
            if (bind_gstreamer(libraries[i], versions[i]) == 0) break;
        }
    }
    if (!g_gst_handle) {
        log_message("Kindle firmware GStreamer runtime is unavailable");
        return -1;
    }

    if (g_gst_version == 10) {
        snprintf(pipeline_text, sizeof(pipeline_text),
            "filesrc location=\"%s\" ! "
            "audio/x-raw-int,rate=(int)%u,channels=(int)2,width=(int)16,"
            "depth=(int)16,endianness=(int)1234,signed=(boolean)true ! "
            "queue max-size-time=500000000 ! audioconvert ! audioresample ! "
            "audio/x-raw-int,rate=(int)44100,channels=(int)2,width=(int)16,"
            "depth=(int)16,endianness=(int)1234,signed=(boolean)true ! %s",
            g_fifo_path, input_rate, sink_name);
    } else {
        snprintf(pipeline_text, sizeof(pipeline_text),
            "filesrc location=\"%s\" ! "
            "audio/x-raw,format=(string)S16LE,rate=(int)%u,channels=(int)2,"
            "layout=(string)interleaved ! queue max-size-time=500000000 ! "
            "audioconvert ! audioresample ! "
            "audio/x-raw,format=(string)S16LE,rate=(int)44100,channels=(int)2,"
            "layout=(string)interleaved ! %s",
            g_fifo_path, input_rate, sink_name);
    }

    {
        void *parse_error = NULL;
        char *debug = NULL;
        int state_result;
        g_pipeline = gst_parse_launch_fn(pipeline_text, &parse_error);
        if (parse_error) {
            log_message("GStreamer rejected the Bluetooth audio pipeline");
            free_parse_error(parse_error, debug);
        }
        if (!g_pipeline || parse_error) {
            release_gstreamer_pipeline();
            return -1;
        }

        g_bus = gst_element_get_bus_fn(g_pipeline);
        state_result = gst_element_set_state_fn(g_pipeline, GST_STATE_PLAYING);
        if (state_result == GST_STATE_CHANGE_FAILURE || !g_bus) {
            log_message("GStreamer could not start the Kindle Bluetooth audio sink");
            release_gstreamer_pipeline();
            return -1;
        }
    }

    fprintf(stderr, "KindleHF audio: GStreamer %d pipeline started (input=%u Hz, output=44100 Hz)\n",
            g_gst_version, input_rate);
    fflush(stderr);
    return 0;
}

static int should_stop(void) {
    int stop;
    pthread_mutex_lock(&g_lock);
    stop = g_stopping || g_failed;
    pthread_mutex_unlock(&g_lock);
    return stop;
}

static size_t queue_pop(uint8_t *out, size_t capacity) {
    size_t take, first;
    pthread_mutex_lock(&g_lock);
    while (g_used == 0 && !g_stopping && !g_failed)
        pthread_cond_wait(&g_ready, &g_lock);
    if (g_used == 0) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    take = g_used < capacity ? g_used : capacity;
    take &= ~(size_t)3u;
    first = AUDIO_QUEUE_BYTES - g_read_pos;
    if (first > take) first = take;
    memcpy(out, g_queue + g_read_pos, first);
    if (take > first) memcpy(out + first, g_queue, take - first);
    g_read_pos = (g_read_pos + take) % AUDIO_QUEUE_BYTES;
    g_used -= take;
    pthread_mutex_unlock(&g_lock);
    return take;
}

static void set_writer_error(const char *message) {
    pthread_mutex_lock(&g_lock);
    g_failed = 1;
    pthread_cond_broadcast(&g_ready);
    pthread_mutex_unlock(&g_lock);
    log_message(message);
}

static void *writer_thread(void *unused) {
    uint8_t chunk[AUDIO_WRITE_CHUNK];
    int fd = g_fifo_fd;
    sigset_t blocked;
    (void)unused;

    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &blocked, NULL);
    if (fd < 0) {
        set_writer_error("audio FIFO was not opened before the streaming thread");
        return NULL;
    }

    for (;;) {
        size_t bytes = queue_pop(chunk, sizeof(chunk));
        size_t offset = 0;
        if (bytes == 0) break;

        while (offset < bytes && !should_stop()) {
            ssize_t written = write(fd, chunk + offset, bytes - offset);
            if (written > 0) {
                offset += (size_t)written;
            } else if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                struct pollfd pfd;
                pfd.fd = fd;
                pfd.events = POLLOUT;
                pfd.revents = 0;
                (void)poll(&pfd, 1, 100);
            } else {
                set_writer_error("the Kindle Bluetooth audio stream closed unexpectedly");
                return NULL;
            }
        }
        if (should_stop()) break;
    }

    return NULL;
}

static void queue_push(const uint8_t *data, size_t bytes) {
    size_t free_bytes, drop, first;
    if (!data || bytes < 4) return;
    bytes &= ~(size_t)3u;
    if (bytes > AUDIO_QUEUE_BYTES) {
        size_t skip = bytes - AUDIO_QUEUE_BYTES;
        data += skip;
        bytes = AUDIO_QUEUE_BYTES;
    }

    pthread_mutex_lock(&g_lock);
    if (!g_active || g_stopping || g_failed) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    free_bytes = AUDIO_QUEUE_BYTES - g_used;
    if (bytes > free_bytes) {
        drop = bytes - free_bytes;
        drop = (drop + 3u) & ~(size_t)3u;
        if (drop > g_used) drop = g_used;
        g_read_pos = (g_read_pos + drop) % AUDIO_QUEUE_BYTES;
        g_used -= drop;
    }
    first = AUDIO_QUEUE_BYTES - g_write_pos;
    if (first > bytes) first = bytes;
    memcpy(g_queue + g_write_pos, data, first);
    if (bytes > first) memcpy(g_queue, data + first, bytes - first);
    g_write_pos = (g_write_pos + bytes) % AUDIO_QUEUE_BYTES;
    g_used += bytes;
    pthread_cond_signal(&g_ready);
    pthread_mutex_unlock(&g_lock);
}

int audio_output_start(unsigned input_sample_rate) {
    int rc;
    static unsigned instance;

    if (input_sample_rate < 8000u || input_sample_rate > 96000u) {
        log_message("unsupported audio sample rate");
        return -1;
    }
    if (audio_output_is_active() && g_input_rate == input_sample_rate) return 0;
    audio_output_stop();

    snprintf(g_fifo_path, sizeof(g_fifo_path), "/tmp/kindlehf-audio-%ld-%u.fifo",
             (long)getpid(), ++instance);
    unlink(g_fifo_path);
    if (mkfifo(g_fifo_path, 0600) != 0) {
        log_message("could not create the audio FIFO");
        return -1;
    }
    /* Open both FIFO ends before GStreamer enters PLAYING. This avoids a
     * blocking filesrc open while gst_element_set_state is changing state. */
    g_fifo_fd = open(g_fifo_path, O_RDWR | O_NONBLOCK);
    if (g_fifo_fd < 0) {
        log_message("could not open the audio FIFO");
        unlink(g_fifo_path);
        g_fifo_path[0] = '\0';
        return -1;
    }
    g_input_rate = input_sample_rate;

    if (create_pipeline(input_sample_rate) != 0) {
        close(g_fifo_fd);
        g_fifo_fd = -1;
        unlink(g_fifo_path);
        g_fifo_path[0] = '\0';
        return -1;
    }

    pthread_mutex_lock(&g_lock);
    g_read_pos = g_write_pos = g_used = 0;
    g_mono_frames = 0;
    g_stopping = 0;
    g_failed = 0;
    g_active = 1;
    pthread_mutex_unlock(&g_lock);

    rc = pthread_create(&g_writer, NULL, writer_thread, NULL);
    if (rc != 0) {
        pthread_mutex_lock(&g_lock);
        g_active = 0;
        g_stopping = 1;
        pthread_mutex_unlock(&g_lock);
        release_gstreamer_pipeline();
        close(g_fifo_fd);
        g_fifo_fd = -1;
        unlink(g_fifo_path);
        g_fifo_path[0] = '\0';
        log_message("could not start the audio streaming thread");
        return -1;
    }
    g_writer_started = 1;
    return 0;
}

void audio_output_stop(void) {
    pthread_mutex_lock(&g_lock);
    if (!g_active && !g_pipeline && !g_writer_started) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_stopping = 1;
    g_used = 0;
    pthread_cond_broadcast(&g_ready);
    pthread_mutex_unlock(&g_lock);

    if (g_writer_started) {
        pthread_join(g_writer, NULL);
        g_writer_started = 0;
    }
    if (g_fifo_fd >= 0) {
        close(g_fifo_fd);
        g_fifo_fd = -1;
    }
    release_gstreamer_pipeline();
    if (g_fifo_path[0]) unlink(g_fifo_path);
    g_fifo_path[0] = '\0';

    pthread_mutex_lock(&g_lock);
    g_active = 0;
    g_stopping = 0;
    g_failed = 0;
    g_read_pos = g_write_pos = g_used = 0;
    g_mono_frames = 0;
    pthread_mutex_unlock(&g_lock);
}

int audio_output_is_active(void) {
    int active;
    pthread_mutex_lock(&g_lock);
    active = g_active && !g_stopping && !g_failed;
    pthread_mutex_unlock(&g_lock);
    return active;
}

void audio_output_poll(void) {
    void *message;
    if (!audio_output_is_active() || !g_bus || !gst_bus_poll_fn) return;
    message = gst_bus_poll_fn(g_bus, GST_MESSAGE_ERROR, 0);
    if (message) {
        if (gst_message_parse_error_fn) {
            void *error = NULL;
            char *debug = NULL;
            gst_message_parse_error_fn(message, &error, &debug);
            if (error) {
                /* The message is intentionally generic: GError layout is GLib-private here. */
                log_message("GStreamer reported a Bluetooth audio playback error");
                free_parse_error(error, debug);
            } else if (debug && g_free_fn) {
                g_free_fn(debug);
            }
        } else {
            log_message("GStreamer reported a Bluetooth audio playback error");
        }
        if (gst_message_unref_fn) gst_message_unref_fn(message);
        pthread_mutex_lock(&g_lock);
        g_failed = 1;
        pthread_mutex_unlock(&g_lock);
    }
}

void audio_output_write_stereo_s16(const int16_t *samples, size_t frames) {
    if (!samples || frames == 0 || frames > SIZE_MAX / 4u) return;
    queue_push((const uint8_t *)samples, frames * 4u);
}

void audio_output_write_mono_float(float sample) {
    int16_t value;
    if (sample > 1.0f) sample = 1.0f;
    if (sample < -1.0f) sample = -1.0f;
    value = (int16_t)(sample * 32767.0f);
    g_mono_batch[g_mono_frames * 2u] = value;
    g_mono_batch[g_mono_frames * 2u + 1u] = value;
    g_mono_frames++;
    if (g_mono_frames == AUDIO_BATCH_FRAMES) {
        audio_output_write_stereo_s16(g_mono_batch, g_mono_frames);
        g_mono_frames = 0;
    }
}
