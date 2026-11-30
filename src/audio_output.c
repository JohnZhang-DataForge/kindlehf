#define _GNU_SOURCE
#include "audio_output.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define AUDIO_RING_BYTES (512u * 1024u)
#define AUDIO_WRITE_CHUNK 8192u
#define GST_STATE_NULL 1
#define GST_STATE_PLAYING 4

typedef void (*gst_init_fn)(int *, char ***);
typedef void *(*gst_parse_launch_fn)(const char *, void **);
typedef int (*gst_element_set_state_fn)(void *, int);
typedef void (*gst_object_unref_fn)(void *);

static void *g_gst;
static void *g_pipeline;
static gst_element_set_state_fn g_set_state;
static gst_object_unref_fn g_unref;
static char g_fifo_path[128];
static unsigned char g_ring[AUDIO_RING_BYTES];
static size_t g_head, g_tail, g_used;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ready = PTHREAD_COND_INITIALIZER;
static pthread_t g_writer;
static int g_writer_created;
static int g_running;
static int g_stopping;
static unsigned g_rate;
static unsigned g_channels;
static int g_logged_drop;

static void *load_symbol(void *library, const char *name) {
    void *symbol = dlsym(library, name);
    if (!symbol) fprintf(stderr, "Audio: missing GStreamer symbol %s: %s\n", name, dlerror());
    return symbol;
}

static int load_gstreamer(int *is_010) {
    static const char *const names_010[] = {
        "libgstreamer-0.10.so.0", "/usr/lib/libgstreamer-0.10.so.0", NULL
    };
    static const char *const names_1[] = {
        "libgstreamer-1.0.so.0", "/usr/lib/libgstreamer-1.0.so.0", NULL
    };
    gst_init_fn gst_init_ptr = NULL;
    gst_parse_launch_fn parse_ptr = NULL;
    int i, argc = 0;

    for (i = 0; names_010[i] && !g_gst; i++) g_gst = dlopen(names_010[i], RTLD_NOW | RTLD_GLOBAL);
    *is_010 = g_gst != NULL;
    if (!g_gst) {
        for (i = 0; names_1[i] && !g_gst; i++) g_gst = dlopen(names_1[i], RTLD_NOW | RTLD_GLOBAL);
        *is_010 = 0;
    }
    if (!g_gst) {
        fprintf(stderr, "Audio: Kindle GStreamer runtime not found: %s\n", dlerror());
        return -1;
    }

    gst_init_ptr = (gst_init_fn)load_symbol(g_gst, "gst_init");
    parse_ptr = (gst_parse_launch_fn)load_symbol(g_gst, "gst_parse_launch");
    g_set_state = (gst_element_set_state_fn)load_symbol(g_gst, "gst_element_set_state");
    g_unref = (gst_object_unref_fn)load_symbol(g_gst, "gst_object_unref");
    if (!gst_init_ptr || !parse_ptr || !g_set_state || !g_unref) return -1;

    setenv("GST_PLUGIN_PATH", "/usr/lib/gstreamer-0.10:/usr/lib/gstreamer-1.0", 0);
    setenv("GST_PLUGIN_SYSTEM_PATH", "/usr/lib/gstreamer-0.10:/usr/lib/gstreamer-1.0", 0);
    gst_init_ptr(&argc, NULL);

    {
        char description[768];
        void *error = NULL;
        if (*is_010) {
            snprintf(description, sizeof(description),
                "filesrc location=%s ! "
                "audio/x-raw-int,endianness=(int)1234,signed=(boolean)true,"
                "width=(int)16,depth=(int)16,rate=(int)%u,channels=(int)%u "
                "! mixersink stream-type=Music sync=true",
                g_fifo_path, g_rate, g_channels);
        } else {
            snprintf(description, sizeof(description),
                "filesrc location=%s ! "
                "audio/x-raw,format=(string)S16LE,rate=(int)%u,"
                "channels=(int)%u,layout=(string)interleaved "
                "! mixersink stream-type=Music sync=true",
                g_fifo_path, g_rate, g_channels);
        }
        parse_ptr = (gst_parse_launch_fn)load_symbol(g_gst, "gst_parse_launch");
        g_pipeline = parse_ptr(description, &error);
        if (!g_pipeline) {
            fprintf(stderr, "Audio: cannot create Kindle mixersink pipeline: %s\n", description);
            return -1;
        }
        fprintf(stderr, "Audio: GStreamer %s pipeline: %s\n",
                *is_010 ? "0.10" : "1.x", description);
    }
    return 0;
}

static void short_sleep(void) {
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 100000000L;
    nanosleep(&ts, NULL);
}

static void ring_copy_out(unsigned char *destination, size_t count) {
    size_t first = count;
    if (first > AUDIO_RING_BYTES - g_head) first = AUDIO_RING_BYTES - g_head;
    memcpy(destination, g_ring + g_head, first);
    if (count > first) memcpy(destination + first, g_ring, count - first);
    g_head = (g_head + count) % AUDIO_RING_BYTES;
    g_used -= count;
}

static void *audio_writer_main(void *unused) {
    unsigned char buffer[AUDIO_WRITE_CHUNK];
    int fd = -1;
    (void)unused;

    for (;;) {
        size_t count;
        int stopping, silence = 0;
        pthread_mutex_lock(&g_lock);
        stopping = g_stopping;
        if (g_used == 0 && !stopping) {
            struct timespec deadline;
            clock_gettime(CLOCK_REALTIME, &deadline);
            deadline.tv_nsec += 100000000L;
            if (deadline.tv_nsec >= 1000000000L) {
                deadline.tv_sec++;
                deadline.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&g_ready, &g_lock, &deadline);
        }
        stopping = g_stopping;
        if (stopping) {
            g_used = 0;
            pthread_mutex_unlock(&g_lock);
            break;
        }
        if (g_used == 0) {
            /* Keep the A2DP mixer stream alive during pause/menu idle. */
            count = (size_t)g_rate * g_channels * 2u / 10u;
            if (count > sizeof(buffer)) count = sizeof(buffer);
            memset(buffer, 0, count);
            silence = 1;
        } else {
            count = g_used < sizeof(buffer) ? g_used : sizeof(buffer);
            ring_copy_out(buffer, count);
        }
        pthread_mutex_unlock(&g_lock);

        while (fd < 0 && !stopping) {
            fd = open(g_fifo_path, O_WRONLY | O_NONBLOCK);
            if (fd < 0 && errno != ENXIO && errno != EINTR) {
                fprintf(stderr, "Audio: FIFO open failed: %s\n", strerror(errno));
                pthread_mutex_lock(&g_lock);
                g_stopping = 1;
                pthread_mutex_unlock(&g_lock);
                break;
            }
            if (fd < 0) short_sleep();
            pthread_mutex_lock(&g_lock);
            stopping = g_stopping;
            pthread_mutex_unlock(&g_lock);
        }
        if (fd < 0) {
            pthread_mutex_lock(&g_lock);
            stopping = g_stopping;
            pthread_mutex_unlock(&g_lock);
            if (stopping) break;
            continue;
        }

        {
            size_t offset = 0;
            while (offset < count) {
                ssize_t written = write(fd, buffer + offset, count - offset);
                if (written > 0) {
                    offset += (size_t)written;
                    continue;
                }
                if (written < 0 && errno == EINTR) continue;
                if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    struct pollfd pfd;
                    pfd.fd = fd;
                    pfd.events = POLLOUT;
                    pfd.revents = 0;
                    (void)poll(&pfd, 1, 100);
                    pthread_mutex_lock(&g_lock);
                    stopping = g_stopping;
                    pthread_mutex_unlock(&g_lock);
                    if (stopping) break;
                    continue;
                }
                if (written < 0 && errno == EPIPE) {
                    close(fd);
                    fd = -1;
                    break;
                }
                fprintf(stderr, "Audio: FIFO write failed: %s\n",
                        written == 0 ? "zero-length write" : strerror(errno));
                pthread_mutex_lock(&g_lock);
                g_stopping = 1;
                pthread_mutex_unlock(&g_lock);
                break;
            }
        }
        if (silence && !stopping) {
            struct timespec duration;
            uint64_t ns = (uint64_t)count * 1000000000ULL /
                          ((uint64_t)g_rate * g_channels * 2u);
            duration.tv_sec = (time_t)(ns / 1000000000ULL);
            duration.tv_nsec = (long)(ns % 1000000000ULL);
            nanosleep(&duration, NULL);
        }
        pthread_mutex_lock(&g_lock);
        stopping = g_stopping;
        pthread_mutex_unlock(&g_lock);
    }
    if (fd >= 0) close(fd);
    return NULL;
}

static int bluetooth_audio_connected(void) {
    FILE *pipe = popen("lipc-get-prop com.lab126.audiomgrd audioOutputConnected 2>/dev/null", "r");
    char value[32];
    int connected = -1;
    if (!pipe) return -1;
    if (fgets(value, sizeof(value), pipe)) {
        char *end = NULL;
        long parsed = strtol(value, &end, 10);
        if (end != value) connected = parsed != 0;
    }
    pclose(pipe);
    return connected;
}

int audio_output_start(unsigned sample_rate, unsigned channels) {
    int is_010 = 1;
    int state_result;
    int connected;
    char fifo_dir[32] = "/var/tmp";

    audio_output_stop();
    if (sample_rate < 8000 || sample_rate > 96000 || channels < 1 || channels > 2) {
        fprintf(stderr, "Audio: unsupported format %u Hz, %u channels\n", sample_rate, channels);
        return -1;
    }
    connected = bluetooth_audio_connected();
    if (connected == 0) {
        fprintf(stderr, "Audio: no Bluetooth audio device connected. Pair headphones in Kindle Settings.\n");
        return -1;
    }

    g_rate = sample_rate;
    g_channels = channels;
    if (access(fifo_dir, W_OK | X_OK) != 0) snprintf(fifo_dir, sizeof(fifo_dir), "/tmp");
    snprintf(g_fifo_path, sizeof(g_fifo_path), "%s/kindlehf-audio-%ld.fifo", fifo_dir, (long)getpid());
    unlink(g_fifo_path);
    if (mkfifo(g_fifo_path, 0600) != 0) {
        fprintf(stderr, "Audio: cannot create FIFO %s: %s\n", g_fifo_path, strerror(errno));
        return -1;
    }

    if (load_gstreamer(&is_010) != 0) {
        if (g_pipeline && g_set_state) g_set_state(g_pipeline, GST_STATE_NULL);
        if (g_pipeline && g_unref) g_unref(g_pipeline);
        g_pipeline = NULL;
        if (g_gst) dlclose(g_gst);
        g_gst = NULL;
        unlink(g_fifo_path);
        return -1;
    }
    state_result = g_set_state(g_pipeline, GST_STATE_PLAYING);
    if (state_result == 0) {
        fprintf(stderr, "Audio: Kindle mixersink refused PLAYING state\n");
        g_set_state(g_pipeline, GST_STATE_NULL);
        g_unref(g_pipeline);
        g_pipeline = NULL;
        dlclose(g_gst);
        g_gst = NULL;
        unlink(g_fifo_path);
        return -1;
    }

    signal(SIGPIPE, SIG_IGN);
    pthread_mutex_lock(&g_lock);
    g_head = g_tail = g_used = 0;
    g_stopping = 0;
    g_running = 1;
    g_logged_drop = 0;
    pthread_mutex_unlock(&g_lock);
    if (pthread_create(&g_writer, NULL, audio_writer_main, NULL) != 0) {
        fprintf(stderr, "Audio: cannot start writer thread\n");
        pthread_mutex_lock(&g_lock);
        g_running = 0;
        g_stopping = 1;
        pthread_mutex_unlock(&g_lock);
        g_set_state(g_pipeline, GST_STATE_NULL);
        g_unref(g_pipeline);
        g_pipeline = NULL;
        dlclose(g_gst);
        g_gst = NULL;
        unlink(g_fifo_path);
        return -1;
    }
    g_writer_created = 1;
    fprintf(stderr, "Audio: Bluetooth output started (%u Hz, %u channels)\n",
            g_rate, g_channels);
    return 0;
}

void audio_output_stop(void) {
    pthread_mutex_lock(&g_lock);
    if (!g_running && !g_writer_created && !g_pipeline && !g_gst) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_running = 0;
    g_stopping = 1;
    pthread_cond_broadcast(&g_ready);
    pthread_mutex_unlock(&g_lock);

    if (g_writer_created) {
        pthread_join(g_writer, NULL);
        g_writer_created = 0;
    }
    if (g_pipeline && g_set_state) g_set_state(g_pipeline, GST_STATE_NULL);
    if (g_pipeline && g_unref) g_unref(g_pipeline);
    g_pipeline = NULL;
    if (g_gst) dlclose(g_gst);
    g_gst = NULL;
    g_set_state = NULL;
    g_unref = NULL;
    if (g_fifo_path[0]) unlink(g_fifo_path);
    g_fifo_path[0] = '\0';
    pthread_mutex_lock(&g_lock);
    g_head = g_tail = g_used = 0;
    g_stopping = 0;
    pthread_mutex_unlock(&g_lock);
}

static void queue_bytes(const void *data, size_t bytes) {
    size_t first;
    if (!data || !bytes) return;
    pthread_mutex_lock(&g_lock);
    if (!g_running || g_stopping) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (bytes > AUDIO_RING_BYTES - g_used) {
        if (!g_logged_drop) {
            fprintf(stderr, "Audio: output buffer full; dropping audio samples to keep game responsive\n");
            g_logged_drop = 1;
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }
    first = bytes;
    if (first > AUDIO_RING_BYTES - g_tail) first = AUDIO_RING_BYTES - g_tail;
    memcpy(g_ring + g_tail, data, first);
    if (bytes > first) memcpy(g_ring, (const unsigned char *)data + first, bytes - first);
    g_tail = (g_tail + bytes) % AUDIO_RING_BYTES;
    g_used += bytes;
    pthread_cond_signal(&g_ready);
    pthread_mutex_unlock(&g_lock);
}

void audio_output_push_stereo(const int16_t *samples, size_t frames) {
    if (frames > SIZE_MAX / (2u * sizeof(int16_t))) return;
    queue_bytes(samples, frames * 2u * sizeof(int16_t));
}

void audio_output_push_mono_float(void *unused, float sample) {
    int16_t value;
    int16_t pair[2];
    (void)unused;
    if (sample > 1.0f) sample = 1.0f;
    if (sample < -1.0f) sample = -1.0f;
    value = (int16_t)(sample * 32767.0f);
    pair[0] = pair[1] = value;
    queue_bytes(pair, sizeof(pair));
}

void audio_output_nes_sample(void *unused, float sample) {
    audio_output_push_mono_float(unused, sample);
}
