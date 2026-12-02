#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <gdk/gdkrgb.h>
#include "file_picker.h"
#include "rom_compat.h"
#include "snes_core.h"
#include "framebuffer_blit.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <fbink.h>
#include <xnes.h>

#define BROWSE_ROOT_DEFAULT "/mnt/us"
#define MAX_PATH_LEN 1024
#define INPUT_SCAN_LIMIT 32
#define SCALE_MAP_MAX_DIM 2048
#define SETTINGS_PATH "/mnt/us/nes/config.ini"
#define DISPLAY_FPS_MIN 1
#define DISPLAY_FPS_MAX 60

static int fbfd = FBFD_AUTO;
static FBInkConfig fb_cfg;
static FBInkState fb_state;
static uint8_t *fb_mem;
static size_t fb_mem_len;
static uint32_t fb_line_length, fb_xoffset, fb_yoffset;
static unsigned display_submit_count;
static int screen_w, screen_h;
static uint8_t *screen_buf, *game_buf;
static int game_x, game_y, game_w, game_h;
static char root_dir[MAX_PATH_LEN] = BROWSE_ROOT_DEFAULT;
static char current_dir[MAX_PATH_LEN] = BROWSE_ROOT_DEFAULT;
static struct xnes_ctx_t *nes;
enum EmulatorSystem { SYSTEM_NONE, SYSTEM_NES, SYSTEM_SNES };
static enum EmulatorSystem active_system = SYSTEM_NONE;
static GtkWidget *main_window, *game_window, *game_drawing_area;
static int picker_requested;
static int in_game, paused, menu_open;
static int display_settings_open, touch_reset_requested;
static int display_settings_draft_fbink_mode, display_settings_draft_fps;
static int display_settings_save_error;
static unsigned touch_debug_events, touch_debug_reports, touch_debug_downs;
static volatile sig_atomic_t quitting;
static uint64_t next_game_update_ns, next_display_update_ns;
static int fbink_mode = 1; /* Keep the previously working direct-FBInk renderer as default. */
static int max_fps = 30;
static int save_display_settings(void);
static void render_game(int full_refresh);
static uint16_t scale_x_map[SCALE_MAP_MAX_DIM], scale_y_map[SCALE_MAP_MAX_DIM];
static int scale_map_width, scale_map_height, scale_map_source_width, scale_map_source_height;
static uint64_t perf_core_ns, perf_video_callback_ns, perf_render_ns;
static uint64_t perf_blit_ns, perf_refresh_ns, perf_window_start_ns, perf_cpu_start_ns;
static unsigned perf_core_frames, perf_render_frames;
static uint64_t monotonic_ns(void);
static void release_framebuffer_memory(void);

#define MAX_TOUCH_POINTS 10
struct TouchPoint {
    int raw_x, raw_y, have_x, have_y, active;
};
struct Touch {
    int fd, x_code, y_code, x_min, x_max, y_min, y_max;
    int tracking_code, slot_code, slot_min, slot_count, current_slot;
    int is_multitouch, was_active, swap_axes, mirror_x, mirror_y;
    struct TouchPoint points[MAX_TOUCH_POINTS];
};
static struct Touch touch = { .fd = -1, .tracking_code = -1, .slot_code = -1 };

static const uint8_t font5x7[36][5] = {
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
    {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
    {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
    {0x00,0x41,0x7f,0x41,0x00}, {0x20,0x40,0x41,0x3f,0x01},
    {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
    {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
    {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
    {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
    {0x3f,0x40,0x38,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    {0x3e,0x45,0x49,0x51,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
    {0x62,0x51,0x49,0x49,0x46}, {0x22,0x41,0x49,0x49,0x36},
    {0x18,0x14,0x12,0x7f,0x10}, {0x2f,0x49,0x49,0x49,0x31},
    {0x3e,0x49,0x49,0x49,0x32}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x26,0x49,0x49,0x29,0x1e}
};

static void on_signal(int sig) { (void)sig; quitting = 1; }

static void fill_rect(uint8_t *buf, int w, int h, int x, int y, int rw, int rh, uint8_t c) {
    int yy;
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (x + rw > w) rw = w - x;
    if (y + rh > h) rh = h - y;
    if (rw <= 0 || rh <= 0) return;
    for (yy = y; yy < y + rh; yy++)
        memset(buf + (size_t)yy * (size_t)w + (size_t)x, c, (size_t)rw);
}

static void rect(uint8_t *buf, int w, int h, int x, int y, int rw, int rh, uint8_t c) {
    if (rw < 2 || rh < 2) return;
    fill_rect(buf, w, h, x, y, rw, 2, c);
    fill_rect(buf, w, h, x, y + rh - 2, rw, 2, c);
    fill_rect(buf, w, h, x, y, 2, rh, c);
    fill_rect(buf, w, h, x + rw - 2, y, 2, rh, c);
}

static void circle(uint8_t *buf, int w, int h, int cx, int cy, int r, uint8_t c, int filled) {
    int x, y;
    for (y = -r; y <= r; y++) for (x = -r; x <= r; x++) {
        int d = x*x + y*y;
        if ((filled && d <= r*r) || (!filled && d <= r*r && d >= (r-3)*(r-3))) {
            int px = cx + x, py = cy + y;
            if (px >= 0 && px < w && py >= 0 && py < h) buf[(size_t)py*w + px] = c;
        }
    }
}

static const uint8_t *glyph_for(char ch) {
    static const uint8_t dash[5] = {8,8,8,8,8};
    static const uint8_t dot[5] = {0,0x60,0x60,0,0};
    static const uint8_t slash[5] = {0x60,0x18,0x06,0x01,0};
    ch = (char)toupper((unsigned char)ch);
    if (ch >= 'A' && ch <= 'Z') return font5x7[ch - 'A'];
    if (ch >= '0' && ch <= '9') return font5x7[26 + ch - '0'];
    if (ch == '-') return dash;
    if (ch == '.') return dot;
    if (ch == '/') return slash;
    return NULL;
}

static void draw_text(uint8_t *buf, int w, int h, int x, int y, const char *s, int scale, uint8_t c) {
    int i, col, row, dx, dy;
    for (i = 0; s[i]; i++, x += 6 * scale) {
        const uint8_t *g = glyph_for(s[i]);
        if (!g) continue;
        for (col = 0; col < 5; col++) for (row = 0; row < 7; row++) {
            if (!(g[col] & (1u << row))) continue;
            for (dy = 0; dy < scale; dy++) for (dx = 0; dx < scale; dx++) {
                int px = x + col*scale + dx, py = y + row*scale + dy;
                if (px >= 0 && px < w && py >= 0 && py < h) buf[(size_t)py*w + px] = c;
            }
        }
    }
}

static void center_text(uint8_t *buf, int w, int h, int y, const char *s, int scale, uint8_t c) {
    int width = (int)strlen(s) * 6 * scale - scale;
    draw_text(buf, w, h, (w - width) / 2, y, s, scale, c);
}

static void copy_gray_rect_to_screen(const uint8_t *src, int w, int h, int x, int y) {
    int src_x = 0, src_y = 0, src_stride = w, row;
    if (!src || !screen_buf || w <= 0 || h <= 0) return;
    if (src == screen_buf) return;
    if (x < 0) { src_x = -x; w -= src_x; x = 0; }
    if (y < 0) { src_y = -y; h -= src_y; y = 0; }
    if (x >= screen_w || y >= screen_h) return;
    if (w > screen_w - x) w = screen_w - x;
    if (h > screen_h - y) h = screen_h - y;
    if (w <= 0 || h <= 0) return;
    for (row = 0; row < h; row++)
        memcpy(screen_buf + (size_t)(y + row) * screen_w + x,
               src + (size_t)(src_y + row) * src_stride + src_x,
               (size_t)w);
}
static gboolean on_game_expose(GtkWidget *widget, GdkEventExpose *event, gpointer user_data) {
    GdkRectangle area;
    int x, y, w, h;
    (void)user_data;
    if (!screen_buf || !widget->window || !event) return TRUE;
    area = event->area;
    x = MAX(0, area.x); y = MAX(0, area.y);
    w = MIN(area.width - (x - area.x), screen_w - x);
    h = MIN(area.height - (y - area.y), screen_h - y);
    if (w > 0 && h > 0)
        gdk_draw_gray_image(widget->window, widget->style->fg_gc[GTK_STATE_NORMAL],
                            x, y, w, h, GDK_RGB_DITHER_NONE,
                            screen_buf + (size_t)y * screen_w + x, screen_w);
    return TRUE;
}
static gboolean on_game_window_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data) {
    (void)widget; (void)event; (void)user_data;
    return TRUE;
}
static int show_raw(uint8_t *buf, int w, int h, int x, int y, WFM_MODE_INDEX_T waveform) {
    FBInkConfig cfg = fb_cfg;
    int rc;
    if (!fbink_mode) {
        uint64_t present_start = monotonic_ns();
        copy_gray_rect_to_screen(buf, w, h, x, y);
        if (game_drawing_area && GTK_WIDGET_REALIZED(game_drawing_area))
            gtk_widget_queue_draw_area(game_drawing_area, x, y, w, h);
        if (active_system == SYSTEM_SNES && waveform == WFM_A2)
            perf_refresh_ns += monotonic_ns() - present_start;
        return 0;
    }
    if (!fb_mem || fb_state.bpp != 8) { errno = ENODEV; return -1; }
    {
        uint64_t blit_start = monotonic_ns();
        if (nes_blit_gray8(fb_mem, fb_mem_len, fb_line_length, fb_xoffset, fb_yoffset,
                           (uint32_t)screen_w, (uint32_t)screen_h, buf, w, h, x, y,
                           fb_state.inverted_grayscale) < 0) return -1;
        if (active_system == SYSTEM_SNES && waveform == WFM_A2)
            perf_blit_ns += monotonic_ns() - blit_start;
    }
    cfg.is_flashing = false;
    cfg.wfm_mode = waveform;
    {
        uint64_t refresh_start = monotonic_ns();
        rc = fbink_refresh(fbfd, (uint32_t)y, (uint32_t)x, (uint32_t)w, (uint32_t)h, &cfg);
        if (active_system == SYSTEM_SNES && waveform == WFM_A2)
            perf_refresh_ns += monotonic_ns() - refresh_start;
    }
    if (rc < 0) return rc;
    display_submit_count++;
    /* Do not block the GTK/touch event loop waiting for a full GC16 waveform.
       FBInk has already submitted the update; input polling can continue. */
    return rc;
}

static int path_within_root(const char *path, const char *root) {
    size_t n = strlen(root);
    return strncmp(path, root, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

static int has_extension(const char *path, const char *extension) {
    const char *dot;
    if (!path || !extension) return 0;
    dot = strrchr(path, '.');
    return dot && strcasecmp(dot, extension) == 0;
}
static int is_snes_rom_path(const char *path) {
    return has_extension(path, ".sfc") || has_extension(path, ".smc") ||
           has_extension(path, ".swc") || has_extension(path, ".fig") ||
           has_extension(path, ".bs") || has_extension(path, ".st");
}
static int load_rom_path(const char *path, char *error, size_t error_size) {
    if (error && error_size) error[0] = '\0';
    if (!path) {
        if (error && error_size) snprintf(error, error_size, "No ROM was selected.");
        return -1;
    }
    fprintf(stderr, "KindleHF: opening ROM: %s\n", path);
    fflush(stderr);
    if (has_extension(path, ".nes")) {
        FILE *f;
        long len = -1;
        uint8_t *data;
        uint8_t *core_data = NULL;
        size_t core_size = 0;
        int normalized = 0;
        unsigned mapper = 0;
        f = fopen(path, "rb");
        if (!f) {
            if (error && error_size) snprintf(error, error_size, "Cannot open ROM: %s", strerror(errno));
            return -1;
        }
        if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 16 ||
            len > 64L*1024L*1024L || fseek(f, 0, SEEK_SET) != 0) {
            if (error && error_size) snprintf(error, error_size, "ROM file size is invalid or exceeds 64 MB.");
            fclose(f);
            return -1;
        }
        data = (uint8_t *)malloc((size_t)len);
        if (!data) {
            if (error && error_size) snprintf(error, error_size, "Not enough memory to read this ROM.");
            fclose(f);
            return -1;
        }
        if (fread(data, 1, (size_t)len, f) != (size_t)len) {
            if (error && error_size) snprintf(error, error_size, "Could not read the complete ROM file.");
            free(data);
            fclose(f);
            return -1;
        }
        fclose(f);
        if (nes_rom_prepare_for_libxnes(data, (size_t)len, &core_data, &core_size,
                                        &normalized, &mapper, error, error_size) != 0) {
            free(data);
            return -1;
        }
        free(data);
        snes_core_unload();
        if (nes) { xnes_ctx_free(nes); nes = NULL; }
        nes = xnes_ctx_alloc(core_data, core_size);
        free(core_data);
        if (!nes) {
            if (error && error_size)
                snprintf(error, error_size, "libxnes does not implement mapper %u or rejected this cartridge.", mapper);
            return -1;
        }
        xnes_set_speed(nes, 1.0f);
        active_system = SYSTEM_NES;
        fprintf(stderr, "KindleHF: NES core initialized (mapper=%u normalized=%s)\n",
                mapper, normalized ? "yes" : "no");
    } else if (is_snes_rom_path(path)) {
        const char *core_path = getenv("KINDLEHF_SNES_CORE");
        if (!core_path || !*core_path) core_path = "/mnt/us/nes/bin/snes9x_libretro.so";
        if (nes) { xnes_ctx_free(nes); nes = NULL; }
        if (snes_core_load(core_path, path, error, error_size) != 0) {
            fprintf(stderr, "KindleHF: SNES core load failed: %s\n",
                    (error && error_size && error[0]) ? error : "unknown error");
            return -1;
        }
        perf_core_ns = perf_video_callback_ns = perf_render_ns = 0;
        perf_blit_ns = perf_refresh_ns = perf_window_start_ns = perf_cpu_start_ns = 0;
        perf_core_frames = perf_render_frames = 0;
        active_system = SYSTEM_SNES;
    } else {
        if (error && error_size)
            snprintf(error, error_size, "Unsupported ROM extension. Choose .nes, .sfc, .smc, .swc, .fig, .bs, or .st.");
        return -1;
    }
    in_game = 1;
    paused = 0;
    menu_open = 0;
    return 0;
}

static void show_plain_error_dialog(GtkWindow *parent, const char *message) {
    GtkWidget *dialog;
    GtkWidget *label;
    GtkWidget *area;

    dialog = gtk_dialog_new_with_buttons("NES Emulator", parent, GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "OK", GTK_RESPONSE_OK, NULL);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    label = gtk_label_new(message ? message : "Unknown error");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_misc_set_alignment(GTK_MISC(label), 0.0f, 0.5f);
    gtk_container_set_border_width(GTK_CONTAINER(area), 18);
    gtk_box_pack_start(GTK_BOX(area), label, TRUE, TRUE, 8);
    g_signal_connect_swapped(dialog, "response",
                             G_CALLBACK(gtk_widget_destroy), dialog);
    gtk_widget_show_all(dialog);
}
static void draw_game_ui(void) {
    int cx, cy, r;
    memset(screen_buf, 255, (size_t)screen_w * screen_h);
    fill_rect(screen_buf, screen_w, screen_h, 0, 0, screen_w, 56, 0);
    draw_text(screen_buf, screen_w, screen_h, 18, 18, "BACK", 2, 255);
    draw_text(screen_buf, screen_w, screen_h, screen_w/2 - 24, 18, "MENU", 2, 255);
    draw_text(screen_buf, screen_w, screen_h, screen_w - 132, 18, paused ? "RESUME" : "PAUSE", 2, 255);
    cx = screen_w * 23 / 100; cy = screen_h * 85 / 100; r = screen_w * 13 / 100;
    circle(screen_buf, screen_w, screen_h, cx, cy, r, 0, 0);
    fill_rect(screen_buf, screen_w, screen_h, cx - r/3, cy - r/3, 2*r/3, 2*r/3, 0);
    fill_rect(screen_buf, screen_w, screen_h, cx - r, cy - r/5, 2*r, 2*r/5, 0);
    fill_rect(screen_buf, screen_w, screen_h, cx - r/5, cy - r, 2*r/5, 2*r, 0);
    draw_text(screen_buf, screen_w, screen_h, cx - 5, cy - r/2 - 7, "U", 2, 255);
    draw_text(screen_buf, screen_w, screen_h, cx - 5, cy + r/2 - 7, "D", 2, 255);
    draw_text(screen_buf, screen_w, screen_h, cx - r/2 - 5, cy - 7, "L", 2, 255);
    draw_text(screen_buf, screen_w, screen_h, cx + r/2 - 5, cy - 7, "R", 2, 255);
    if (active_system == SYSTEM_SNES) {
        int face_x = screen_w * 82 / 100, face_y = screen_h * 84 / 100;
        int offset = screen_w * 7 / 100, shoulder_y = screen_h * 68 / 100;
        int shoulder_w = screen_w * 14 / 100, shoulder_h = 30;
        r = screen_w * 5 / 100;
        fill_rect(screen_buf, screen_w, screen_h, screen_w*65/100, shoulder_y, shoulder_w, shoulder_h, 232);
        rect(screen_buf, screen_w, screen_h, screen_w*65/100, shoulder_y, shoulder_w, shoulder_h, 0);
        draw_text(screen_buf, screen_w, screen_h, screen_w*65/100 + shoulder_w/2 - 5, shoulder_y + 8, "L", 2, 0);
        fill_rect(screen_buf, screen_w, screen_h, screen_w*82/100, shoulder_y, shoulder_w, shoulder_h, 232);
        rect(screen_buf, screen_w, screen_h, screen_w*82/100, shoulder_y, shoulder_w, shoulder_h, 0);
        draw_text(screen_buf, screen_w, screen_h, screen_w*82/100 + shoulder_w/2 - 5, shoulder_y + 8, "R", 2, 0);
        circle(screen_buf, screen_w, screen_h, face_x - offset, face_y, r, 0, 0);
        draw_text(screen_buf, screen_w, screen_h, face_x - offset - 5, face_y - 7, "Y", 2, 0);
        circle(screen_buf, screen_w, screen_h, face_x, face_y - offset, r, 0, 0);
        draw_text(screen_buf, screen_w, screen_h, face_x - 5, face_y - offset - 7, "X", 2, 0);
        circle(screen_buf, screen_w, screen_h, face_x, face_y + offset, r, 0, 0);
        draw_text(screen_buf, screen_w, screen_h, face_x - 5, face_y + offset - 7, "B", 2, 0);
        circle(screen_buf, screen_w, screen_h, face_x + offset, face_y, r, 0, 0);
        draw_text(screen_buf, screen_w, screen_h, face_x + offset - 5, face_y - 7, "A", 2, 0);
    } else {
        cx = screen_w * 76 / 100; cy = screen_h * 84 / 100; r = screen_w * 7 / 100;
        circle(screen_buf, screen_w, screen_h, cx, cy, r, 0, 0);
        draw_text(screen_buf, screen_w, screen_h, cx - 5, cy - 7, "A", 2, 0);
        cx = screen_w * 91 / 100;
        circle(screen_buf, screen_w, screen_h, cx, cy, r, 0, 0);
        draw_text(screen_buf, screen_w, screen_h, cx - 5, cy - 7, "B", 2, 0);
    }
    fill_rect(screen_buf, screen_w, screen_h, screen_w*43/100, screen_h*78/100, screen_w*13/100, 30, 232);
    rect(screen_buf, screen_w, screen_h, screen_w*43/100, screen_h*78/100, screen_w*13/100, 30, 0);
    draw_text(screen_buf, screen_w, screen_h, screen_w*43/100 + (screen_w*13/100 - 70)/2, screen_h*78/100 + 8, "SELECT", 2, 0);
    fill_rect(screen_buf, screen_w, screen_h, screen_w*43/100, screen_h*84/100, screen_w*13/100, 30, 232);
    rect(screen_buf, screen_w, screen_h, screen_w*43/100, screen_h*84/100, screen_w*13/100, 30, 0);
    draw_text(screen_buf, screen_w, screen_h, screen_w*43/100 + (screen_w*13/100 - 58)/2, screen_h*84/100 + 8, "START", 2, 0);
}

static void draw_game_menu(void) {
    int pw = screen_w * 80 / 100, ph = screen_h * 60 / 100;
    int px = (screen_w - pw) / 2, py = (screen_h - ph) / 2;
    int bw = pw - 48, bh = ph / 7;
    const int row_y[4] = { ph / 5, (ph * 2) / 5, (ph * 3) / 5, (ph * 4) / 5 };
    const char *labels[4] = { "RESUME", "DISPLAY SETTINGS", "BACK TO LIBRARY", "QUIT EMULATOR" };
    uint8_t *panel = (uint8_t *)malloc((size_t)pw * ph);
    int i;
    if (!panel) return;
    memset(panel, 255, (size_t)pw * ph);
    rect(panel, pw, ph, 0, 0, pw, ph, 0);
    center_text(panel, pw, ph, 20, "GAME OPTIONS", 2, 0);
    for (i = 0; i < 4; i++) {
        fill_rect(panel, pw, ph, 24, row_y[i], bw, bh, 230);
        rect(panel, pw, ph, 24, row_y[i], bw, bh, 0);
        center_text(panel, pw, ph, row_y[i] + bh / 2 - 7, labels[i], 2, 0);
    }
    show_raw(panel, pw, ph, px, py, WFM_GC16);
    free(panel);
}



static void draw_settings_button(uint8_t *panel, int pw, int ph, int x, int y,
                                 int w, int h, const char *label, int selected) {
    fill_rect(panel, pw, ph, x, y, w, h, selected ? 0 : 232);
    rect(panel, pw, ph, x, y, w, h, 0);
    draw_text(panel, pw, ph, x + (w - ((int)strlen(label) * 12 - 2)) / 2,
              y + (h - 14) / 2, label, 2, selected ? 255 : 0);
}

static void draw_display_settings_panel(void) {
    int pw = screen_w * 86 / 100, ph = screen_h * 64 / 100;
    int px = (screen_w - pw) / 2, py = (screen_h - ph) / 2;
    int margin = pw * 8 / 100, button_w = pw * 38 / 100;
    int mode_y = ph * 29 / 100, mode_h = ph * 12 / 100;
    int fps_y = ph * 55 / 100, fps_h = ph * 12 / 100;
    int action_y = ph * 78 / 100, action_h = ph * 12 / 100;
    int fps_less_x = margin, fps_more_x = pw - margin - button_w;
    char fps_label[24];
    uint8_t *panel;

    if (pw < 300 || ph < 300) {
        fprintf(stderr, "KindleHF: display settings panel is too small for %dx%d screen\n", screen_w, screen_h);
        fflush(stderr);
        return;
    }
    panel = (uint8_t *)malloc((size_t)pw * ph);
    if (!panel) {
        fprintf(stderr, "KindleHF: cannot allocate display settings panel\n");
        fflush(stderr);
        return;
    }
    memset(panel, 255, (size_t)pw * ph);
    rect(panel, pw, ph, 0, 0, pw, ph, 0);
    center_text(panel, pw, ph, ph * 6 / 100, "DISPLAY SETTINGS", 2, 0);
    draw_text(panel, pw, ph, margin, ph * 20 / 100, "RENDER MODE", 2, 0);
    draw_settings_button(panel, pw, ph, margin, mode_y, button_w, mode_h,
                         "FBINK", display_settings_draft_fbink_mode);
    draw_settings_button(panel, pw, ph, pw - margin - button_w, mode_y, button_w, mode_h,
                         "GTK2", !display_settings_draft_fbink_mode);

    draw_text(panel, pw, ph, margin, ph * 46 / 100, "MAX DISPLAY FPS", 2, 0);
    draw_settings_button(panel, pw, ph, fps_less_x, fps_y, button_w, fps_h, "LOWER", 0);
    draw_settings_button(panel, pw, ph, fps_more_x, fps_y, button_w, fps_h, "HIGHER", 0);
    snprintf(fps_label, sizeof(fps_label), "%d FPS", display_settings_draft_fps);
    center_text(panel, pw, ph, fps_y + (fps_h - 14) / 2, fps_label, 2, 0);

    draw_settings_button(panel, pw, ph, margin, action_y, button_w, action_h, "CANCEL", 0);
    draw_settings_button(panel, pw, ph, pw - margin - button_w, action_y, button_w, action_h, "APPLY", 1);
    if (display_settings_save_error)
        center_text(panel, pw, ph, ph * 94 / 100, "SAVE FAILED", 1, 0);
    else
        center_text(panel, pw, ph, ph * 94 / 100, "APPLY TO SAVE", 1, 0);

    show_raw(panel, pw, ph, px, py, WFM_GC16);
    free(panel);
}

static void open_display_settings_panel(void) {
    display_settings_draft_fbink_mode = fbink_mode;
    display_settings_draft_fps = max_fps;
    display_settings_save_error = 0;
    display_settings_open = 1;
    fprintf(stderr, "KindleHF: in-game display settings opened\n");
    fflush(stderr);
    draw_display_settings_panel();
}

static void close_display_settings_panel(int apply) {
    int old_fbink_mode = fbink_mode;
    int old_max_fps = max_fps;

    if (apply) {
        fbink_mode = display_settings_draft_fbink_mode;
        max_fps = display_settings_draft_fps;
        if (save_display_settings() != 0) {
            fbink_mode = old_fbink_mode;
            max_fps = old_max_fps;
            display_settings_save_error = 1;
            draw_display_settings_panel();
            return;
        }
        if (old_fbink_mode != fbink_mode) {
            if (fbink_mode) {
                if (game_window) gtk_widget_hide(game_window);
            } else if (game_window) {
                gtk_widget_show_all(game_window);
                gtk_window_fullscreen(GTK_WINDOW(game_window));
            }
        }
        next_display_update_ns = monotonic_ns() +
            (1000000000ULL / (uint64_t)MAX(DISPLAY_FPS_MIN, MIN(max_fps, DISPLAY_FPS_MAX)));
        fprintf(stderr, "KindleHF: in-game display settings applied mode=%s max_fps=%d\n",
                fbink_mode ? "FBInk" : "GTK2", max_fps);
        fflush(stderr);
    } else {
        fprintf(stderr, "KindleHF: in-game display settings cancelled\n");
        fflush(stderr);
    }

    display_settings_open = 0;
    display_settings_save_error = 0;
    /* Repaint the complete paused game screen so no pixels from the larger
       settings panel remain underneath the smaller game-options panel. */
    draw_game_ui();
    render_game(1);
}

static void update_game_viewport(int source_width, int source_height) {
    int available_width = screen_w - 24;
    int available_height = screen_h - (active_system == SYSTEM_SNES ? 320 : 270);
    if (source_width < 1 || source_height < 1 || available_width < 1 || available_height < 1) return;
    if ((long long)source_width * available_height > (long long)source_height * available_width) {
        game_w = available_width; game_h = game_w * source_height / source_width;
    } else {
        game_h = available_height; game_w = game_h * source_width / source_height;
    }
    if (game_w < 1) game_w = 1;
    if (game_h < 1) game_h = 1;
    game_x = (screen_w - game_w) / 2;
    game_y = 60 + (available_height - game_h) / 2;
}

/* Precompute nearest-neighbor coordinates only when the source geometry or
 * viewport changes. This removes two integer divisions from every output
 * pixel on the Cortex-A7 rendering path. */
static int update_scaling_maps(unsigned source_width, unsigned source_height) {
    int x, y;
    if (game_w < 1 || game_h < 1 ||
        game_w > SCALE_MAP_MAX_DIM || game_h > SCALE_MAP_MAX_DIM ||
        source_width > UINT16_MAX || source_height > UINT16_MAX)
        return 0;
    if (scale_map_width != game_w || scale_map_height != game_h ||
        scale_map_source_width != (int)source_width ||
        scale_map_source_height != (int)source_height) {
        for (x = 0; x < game_w; x++)
            scale_x_map[x] = (uint16_t)(((uint64_t)(unsigned)x * source_width) / (unsigned)game_w);
        for (y = 0; y < game_h; y++)
            scale_y_map[y] = (uint16_t)(((uint64_t)(unsigned)y * source_height) / (unsigned)game_h);
        scale_map_width = game_w;
        scale_map_height = game_h;
        scale_map_source_width = (int)source_width;
        scale_map_source_height = (int)source_height;
    }
    return 1;
}

static void render_game(int full_refresh) {
    static const uint8_t bayer[4][4] = {{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
    static unsigned rendered_frames;
    const uint32_t *snes_frame = NULL;
    unsigned source_width = 256, source_height = 240;
    size_t source_pitch = 0;
    unsigned int min_gray = 255, max_gray = 0, dark_pixels = 0;
    int x, y, collect_stats, have_maps;
    uint64_t conversion_start_ns;

    if (active_system == SYSTEM_NES) { if (!nes) return; }
    else if (active_system == SYSTEM_SNES) {
        snes_frame = snes_core_get_frame(&source_width, &source_height, &source_pitch);
        if (!snes_frame) return;
    } else return;

    update_game_viewport((int)source_width, (int)source_height);
    have_maps = update_scaling_maps(source_width, source_height);
    collect_stats = rendered_frames < 3;
    conversion_start_ns = monotonic_ns();

    for (y = 0; y < game_h; y++) {
        unsigned sy = have_maps ? scale_y_map[y] :
            (unsigned)((uint64_t)(unsigned)y * source_height / (unsigned)game_h);
        const uint32_t *snes_row = (active_system == SYSTEM_SNES) ?
            snes_frame + (size_t)sy * (source_pitch / sizeof(uint32_t)) : NULL;
        for (x = 0; x < game_w; x++) {
            unsigned sx = have_maps ? scale_x_map[x] :
                (unsigned)((uint64_t)(unsigned)x * source_width / (unsigned)game_w);
            uint32_t p;
            unsigned int r, g, b, gray;
            unsigned int threshold = (unsigned int)bayer[y & 3][x & 3] * 16u + 8u;

            if (active_system == SYSTEM_NES)
                p = xnes_get_pixel(nes, (int)sx, (int)sy);
            else
                p = snes_row[sx];

            r = (p >> 16) & 255u;
            g = (p >> 8) & 255u;
            b = p & 255u;
            if (active_system == SYSTEM_SNES) {
                /* 77/151/28 approximates the previous 30/59/11 weights on a
                 * 256 scale and avoids a per-pixel integer division. */
                gray = (r * 77u + g * 151u + b * 28u) >> 8;
            } else {
                /* Keep the established NES luminance conversion unchanged. */
                gray = (r * 30u + g * 59u + b * 11u) / 100u;
            }

            if (collect_stats) {
                if (gray < min_gray) min_gray = gray;
                if (gray > max_gray) max_gray = gray;
                if (gray < 240u) dark_pixels++;
            }
            game_buf[(size_t)y * (size_t)game_w + (size_t)x] =
                (gray > threshold) ? 255 : 0;
        }
    }

    if (active_system == SYSTEM_SNES && !full_refresh) {
        perf_render_ns += monotonic_ns() - conversion_start_ns;
        perf_render_frames++;
    }
    if (collect_stats) {
        fprintf(stderr, "KindleHF: rendered frame %u source=%ux%u viewport=%dx%d grayscale=%u..%u nonwhite=%u/%u\n",
                rendered_frames + 1, source_width, source_height, game_w, game_h,
                min_gray, max_gray, dark_pixels, (unsigned)(game_w * game_h));
        fflush(stderr);
    }
    rendered_frames++;

    if (full_refresh) {
        int row;
        for (row = 0; row < game_h; row++)
            memcpy(screen_buf + (size_t)(game_y + row) * screen_w + game_x,
                   game_buf + (size_t)row * game_w, (size_t)game_w);
        show_raw(screen_buf, screen_w, screen_h, 0, 0, WFM_GC16);
    } else show_raw(game_buf, game_w, game_h, game_x, game_y, WFM_A2);

    if (paused && !menu_open) {
        uint8_t overlay[250 * 84];
        memset(overlay, 255, sizeof(overlay));
        rect(overlay, 250, 84, 0, 0, 250, 84, 0);
        center_text(overlay, 250, 84, 34, "PAUSED", 3, 0);
        show_raw(overlay, 250, 84, screen_w/2 - 125, screen_h/2 - 42, WFM_GC16);
    }
    if (menu_open) draw_game_menu();
}

static void release_controller(void) {
    if (active_system == SYSTEM_SNES) snes_core_set_buttons(0);
    else if (active_system == SYSTEM_NES && nes) {
        uint8_t current = nes->ctl.joystick.p1.key;
        if (current) xnes_controller_joystick_p1(&nes->ctl, 0, current);
    }
}
static void set_controller_mask(uint16_t mask) {
    if (paused) mask = 0;
    if (active_system == SYSTEM_SNES) snes_core_set_buttons(mask);
    else if (active_system == SYSTEM_NES && nes) {
        uint8_t current = nes->ctl.joystick.p1.key, next = (uint8_t)mask;
        uint8_t down = (uint8_t)(next & (uint8_t)~current);
        uint8_t up = (uint8_t)(current & (uint8_t)~next);
        if (down || up) xnes_controller_joystick_p1(&nes->ctl, down, up);
    }
}
static uint16_t game_mask_at(int x, int y) {
    int cx = screen_w * 23 / 100, cy = screen_h * 85 / 100;
    int dx = x - cx, dy = y - cy, radius = screen_w * 16 / 100;
    uint16_t mask = 0;
    if (dx*dx + dy*dy <= radius*radius) {
        if (dx < -radius/4) mask |= active_system == SYSTEM_SNES ? SNES_BUTTON_LEFT : XNES_JOYSTICK_LEFT;
        if (dx > radius/4) mask |= active_system == SYSTEM_SNES ? SNES_BUTTON_RIGHT : XNES_JOYSTICK_RIGHT;
        if (dy < -radius/4) mask |= active_system == SYSTEM_SNES ? SNES_BUTTON_UP : XNES_JOYSTICK_UP;
        if (dy > radius/4) mask |= active_system == SYSTEM_SNES ? SNES_BUTTON_DOWN : XNES_JOYSTICK_DOWN;
    }
    if (active_system == SYSTEM_SNES) {
        int fx = screen_w * 82 / 100, fy = screen_h * 84 / 100;
        int off = screen_w * 7 / 100, fr = screen_w * 6 / 100;
        int sy = screen_h * 68 / 100;
        if (y >= sy && y <= sy + 30) {
            if (x >= screen_w*65/100 && x <= screen_w*79/100) mask |= SNES_BUTTON_L;
            if (x >= screen_w*82/100 && x <= screen_w*96/100) mask |= SNES_BUTTON_R;
        }
        dx=x-(fx-off); dy=y-fy; if(dx*dx+dy*dy<=fr*fr) mask|=SNES_BUTTON_Y;
        dx=x-fx; dy=y-(fy-off); if(dx*dx+dy*dy<=fr*fr) mask|=SNES_BUTTON_X;
        dx=x-fx; dy=y-(fy+off); if(dx*dx+dy*dy<=fr*fr) mask|=SNES_BUTTON_B;
        dx=x-(fx+off); dy=y-fy; if(dx*dx+dy*dy<=fr*fr) mask|=SNES_BUTTON_A;
        if (x > screen_w*40/100 && x < screen_w*60/100) {
            if (y > screen_h*76/100 && y < screen_h*83/100) mask |= SNES_BUTTON_SELECT;
            if (y >= screen_h*83/100 && y < screen_h*91/100) mask |= SNES_BUTTON_START;
        }
    } else {
        if (x > screen_w*68/100 && y > screen_h*72/100)
            mask |= (x < screen_w*84/100) ? XNES_JOYSTICK_A : XNES_JOYSTICK_B;
        if (x > screen_w*40/100 && x < screen_w*60/100) {
            if (y > screen_h*76/100 && y < screen_h*83/100) mask |= XNES_JOYSTICK_SELECT;
            if (y >= screen_h*83/100 && y < screen_h*91/100) mask |= XNES_JOYSTICK_START;
        }
    }
    return mask;
}

static int bit_is_set(const unsigned long *bits, int bit) {
    return (int)((bits[bit / (8 * (int)sizeof(unsigned long))] >>
                  (bit % (8 * (int)sizeof(unsigned long)))) & 1UL);
}

static int open_touch_device(void) {
#ifdef KINDLEHF_VIRTUAL_DEVICE
    const char *path = getenv("KINDLEHF_TOUCH_FIFO");
    int fd;
    if (!path || !*path) {
        fprintf(stderr, "VKindle: KINDLEHF_TOUCH_FIFO is not configured\n");
        fflush(stderr);
        return -1;
    }
    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "VKindle: cannot open touch FIFO %s: %s\n", path, strerror(errno));
        fflush(stderr);
        return -1;
    }
    memset(&touch, 0, sizeof(touch));
    touch.fd = fd;
    touch.x_code = ABS_X;
    touch.y_code = ABS_Y;
    touch.x_min = 0;
    touch.x_max = screen_w - 1;
    touch.y_min = 0;
    touch.y_max = screen_h - 1;
    touch.tracking_code = -1;
    touch.slot_code = -1;
    touch.slot_count = 1;
    fprintf(stderr, "VKindle: virtual touchscreen ready (%dx%d) FIFO=%s\n",
            screen_w, screen_h, path);
    fflush(stderr);
    return 0;
#else
    int i;
    for (i = 0; i < INPUT_SCAN_LIMIT; i++) {
        char path[64];
        int fd, xcode = -1, ycode = -1, track = -1, slot = -1;
        char device_name[256] = "unknown";
        unsigned long evbits[(EV_MAX + 8*sizeof(unsigned long))/(8*sizeof(unsigned long))];
        unsigned long absbits[(ABS_MAX + 8*sizeof(unsigned long))/(8*sizeof(unsigned long))];
        unsigned long keybits[(KEY_MAX + 8*sizeof(unsigned long))/(8*sizeof(unsigned long))];
        struct input_absinfo ax, ay, aslot;
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        memset(evbits, 0, sizeof(evbits)); memset(absbits, 0, sizeof(absbits)); memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0 ||
            !bit_is_set(evbits, EV_ABS) ||
            ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) < 0) {
            close(fd); continue;
        }
        if (bit_is_set(absbits, ABS_MT_POSITION_X) && bit_is_set(absbits, ABS_MT_POSITION_Y)) {
            xcode = ABS_MT_POSITION_X; ycode = ABS_MT_POSITION_Y;
            if (bit_is_set(absbits, ABS_MT_TRACKING_ID)) track = ABS_MT_TRACKING_ID;
            if (bit_is_set(absbits, ABS_MT_SLOT)) slot = ABS_MT_SLOT;
        } else if (bit_is_set(absbits, ABS_X) && bit_is_set(absbits, ABS_Y)) {
            xcode = ABS_X; ycode = ABS_Y;
        } else { close(fd); continue; }
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
        if (!bit_is_set(keybits, BTN_TOUCH) &&
            !bit_is_set(keybits, BTN_TOOL_FINGER) && track < 0) { close(fd); continue; }
        if (ioctl(fd, EVIOCGABS(xcode), &ax) < 0 || ioctl(fd, EVIOCGABS(ycode), &ay) < 0) {
            close(fd); continue;
        }
        memset(&touch, 0, sizeof(touch));
        touch.fd = fd; touch.x_code = xcode; touch.y_code = ycode;
        touch.tracking_code = track; touch.slot_code = slot;
        touch.is_multitouch = (xcode == ABS_MT_POSITION_X);
        touch.slot_count = 1;
        if (slot >= 0 && ioctl(fd, EVIOCGABS(slot), &aslot) == 0) {
            touch.slot_min = aslot.minimum;
            touch.slot_count = aslot.maximum - aslot.minimum + 1;
            if (touch.slot_count < 1) touch.slot_count = 1;
            if (touch.slot_count > MAX_TOUCH_POINTS) touch.slot_count = MAX_TOUCH_POINTS;
        } else {
            touch.slot_code = -1;
            touch.slot_min = 0;
        }
        touch.current_slot = 0;
        touch.x_min = ax.minimum; touch.x_max = ax.maximum;
        touch.y_min = ay.minimum; touch.y_max = ay.maximum;
        touch.swap_axes = fb_state.touch_swap_axes;
        touch.mirror_x = fb_state.touch_mirror_x;
        touch.mirror_y = fb_state.touch_mirror_y;
        (void)ioctl(fd, EVIOCGNAME(sizeof(device_name)), device_name);
        fprintf(stderr, "NES: touchscreen=%s name=%s xcode=%d x=%d..%d ycode=%d y=%d..%d tracking=%d slot=%d multitouch=%d slots=%d swap=%d mirror=%d/%d btn_touch=%d btn_finger=%d\n",
                path, device_name, touch.x_code, touch.x_min, touch.x_max,
                touch.y_code, touch.y_min, touch.y_max, touch.tracking_code,
                touch.slot_code, touch.is_multitouch, touch.slot_count,
                touch.swap_axes, touch.mirror_x, touch.mirror_y,
                bit_is_set(keybits, BTN_TOUCH), bit_is_set(keybits, BTN_TOOL_FINGER));
        fflush(stderr);
        return 0;
    }
    fprintf(stderr, "NES: no compatible evdev touchscreen found\n");
    fflush(stderr);
    return -1;
#endif
}
static int scale_axis(int v, int minv, int maxv, int outmax) {
    if (maxv <= minv) return 0;
    if (v < minv) v = minv;
    if (v > maxv) v = maxv;
    return (int)(((long long)(v - minv) * outmax) / (maxv - minv));
}

static void unload_game_core(void) {
    if (active_system == SYSTEM_NES && nes) xnes_ctx_free(nes);
    else if (active_system == SYSTEM_SNES) snes_core_unload();
    nes = NULL;
    active_system = SYSTEM_NONE;
}
static void exit_game(void) {
    release_controller(); unload_game_core();
    in_game = 0; paused = 0; menu_open = 0; display_settings_open = 0;
    next_game_update_ns = next_display_update_ns = 0;
    if (touch.fd >= 0) { close(touch.fd); touch.fd = -1; }
    touch.was_active = 0;
    if (game_window) gtk_widget_hide(game_window);
    if (main_window) gtk_widget_show_all(main_window);
    fprintf(stderr, "KindleHF: game stopped; returning to launcher window\n");
    fflush(stderr);
    if (gtk_main_level() > 0) gtk_main_quit();
}

static void process_touch_point(int x, int y) {
    if (!in_game) return;
    if (display_settings_open) {
        int pw = screen_w * 86 / 100, ph = screen_h * 64 / 100;
        int px = (screen_w - pw) / 2, py = (screen_h - ph) / 2;
        int margin = pw * 8 / 100, button_w = pw * 38 / 100;
        int mode_y = py + ph * 29 / 100, mode_h = ph * 12 / 100;
        int fps_y = py + ph * 55 / 100, fps_h = ph * 12 / 100;
        int action_y = py + ph * 78 / 100, action_h = ph * 12 / 100;
        int left_x = px + margin, right_x = px + pw - margin - button_w;

        if (y >= mode_y && y < mode_y + mode_h) {
            if (x >= left_x && x < left_x + button_w)
                display_settings_draft_fbink_mode = 1;
            else if (x >= right_x && x < right_x + button_w)
                display_settings_draft_fbink_mode = 0;
            display_settings_save_error = 0;
            draw_display_settings_panel();
        } else if (y >= fps_y && y < fps_y + fps_h) {
            if (x >= left_x && x < left_x + button_w) {
                display_settings_draft_fps -= 5;
                if (display_settings_draft_fps < DISPLAY_FPS_MIN)
                    display_settings_draft_fps = DISPLAY_FPS_MIN;
            } else if (x >= right_x && x < right_x + button_w) {
                display_settings_draft_fps += 5;
                if (display_settings_draft_fps > DISPLAY_FPS_MAX)
                    display_settings_draft_fps = DISPLAY_FPS_MAX;
            }
            display_settings_save_error = 0;
            draw_display_settings_panel();
        } else if (y >= action_y && y < action_y + action_h) {
            if (x >= left_x && x < left_x + button_w)
                close_display_settings_panel(0);
            else if (x >= right_x && x < right_x + button_w)
                close_display_settings_panel(1);
            touch_reset_requested = 1;
        }
        return;
    }
    if (menu_open) {
        int panel_h = screen_h * 60 / 100, panel_y = (screen_h - panel_h) / 2;
        int button_h = panel_h / 7, rel_y = y - panel_y;
        int resume_y = panel_h / 5, settings_y = (panel_h * 2) / 5;
        int library_y = (panel_h * 3) / 5, quit_y = (panel_h * 4) / 5;
        if (x < screen_w * 10 / 100 || x > screen_w * 90 / 100) return;
        if (rel_y >= resume_y && rel_y < resume_y + button_h) {
            menu_open = 0; paused = 0; draw_game_ui(); render_game(1);
        } else if (rel_y >= settings_y && rel_y < settings_y + button_h) {
            open_display_settings_panel();
            touch_reset_requested = 1;
        } else if (rel_y >= library_y && rel_y < library_y + button_h) {
            exit_game();
        } else if (rel_y >= quit_y && rel_y < quit_y + button_h) {
            quitting = 1; exit_game();
        }
        fflush(stderr);
        return;
    }
    if (y < screen_h * 8 / 100) {
        if (x < screen_w * 30 / 100) exit_game();
        else if (x >= screen_w * 35 / 100 && x <= screen_w * 65 / 100) {
            menu_open = 1; paused = 1; release_controller(); draw_game_menu();
            fprintf(stderr, "KindleHF: game menu opened\n");
            fflush(stderr);
        } else if (x > screen_w * 70 / 100) {
            paused = !paused; release_controller(); draw_game_ui(); render_game(1);
        }
    }
}

static void poll_touch(void) {
    struct input_event ev;
    ssize_t n;
    if (touch.fd < 0) return;
    while ((n = read(touch.fd, &ev, sizeof(ev))) == (ssize_t)sizeof(ev)) {
        if (touch_debug_events < 64) {
            fprintf(stderr, "NES: touch raw type=%u code=%u value=%d\n",
                    ev.type, ev.code, ev.value);
            fflush(stderr);
            touch_debug_events++;
        }
        if (ev.type == EV_SYN && ev.code == SYN_DROPPED) {
            int i;
            for (i = 0; i < MAX_TOUCH_POINTS; i++) touch.points[i].active = 0;
            touch.was_active = 0;
            release_controller();
            fprintf(stderr, "NES: touchscreen SYN_DROPPED; controller state reset\n");
            fflush(stderr);
            continue;
        }
        if (ev.type == EV_ABS) {
            if (touch.slot_code >= 0 && ev.code == touch.slot_code) {
                int slot = ev.value - touch.slot_min;
                if (slot >= 0 && slot < touch.slot_count) touch.current_slot = slot;
            } else {
                int slot = touch.is_multitouch ? touch.current_slot : 0;
                struct TouchPoint *point = &touch.points[slot];
                if (ev.code == touch.x_code) { point->raw_x = ev.value; point->have_x = 1; }
                if (ev.code == touch.y_code) { point->raw_y = ev.value; point->have_y = 1; }
                if (touch.tracking_code >= 0 && ev.code == touch.tracking_code)
                    point->active = ev.value >= 0;
            }
        } else if (ev.type == EV_KEY &&
                   (ev.code == BTN_TOUCH || ev.code == BTN_TOOL_FINGER) &&
                   (!touch.is_multitouch || touch.tracking_code < 0 ||
                    ev.code == BTN_TOUCH)) {
            touch.points[0].active = ev.value != 0;
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            int any_active = 0, first_x = 0, first_y = 0;
            uint16_t combined_mask = 0;
            int slot;
            for (slot = 0; slot < touch.slot_count; slot++) {
                struct TouchPoint *point = &touch.points[slot];
                int rx, ry, xmin, xmax, ymin, ymax, x, y;
                if (!point->active || !point->have_x || !point->have_y) continue;
                rx = point->raw_x; ry = point->raw_y;
                xmin = touch.x_min; xmax = touch.x_max;
                ymin = touch.y_min; ymax = touch.y_max;
                if (touch.swap_axes) {
                    int t; t=rx; rx=ry; ry=t; t=xmin; xmin=ymin; ymin=t; t=xmax; xmax=ymax; ymax=t;
                }
                x = scale_axis(rx, xmin, xmax, screen_w - 1);
                y = scale_axis(ry, ymin, ymax, screen_h - 1);
                if (touch.mirror_x) x = screen_w - 1 - x;
                if (touch.mirror_y) y = screen_h - 1 - y;
                if (!any_active) { first_x = x; first_y = y; }
                any_active = 1;
                if (in_game && !menu_open) combined_mask |= game_mask_at(x, y);
            }
            if (touch_debug_reports < 32) {
                fprintf(stderr, "KindleHF: touch report active=%d x=%d y=%d mask=0x%04x previous=%d in_game=%d menu=%d\n",
                        any_active, first_x, first_y, (unsigned)combined_mask,
                        touch.was_active, in_game, menu_open);
                fflush(stderr);
                touch_debug_reports++;
            }
            if (any_active && !touch.was_active) {
                if (touch_debug_downs < 32) {
                    fprintf(stderr, "NES: touch down mapped=%d,%d\n", first_x, first_y);
                    fflush(stderr);
                    touch_debug_downs++;
                }
                process_touch_point(first_x, first_y);
                if (touch_reset_requested) break;
            }
            if (in_game) set_controller_mask(combined_mask);
            else if (!any_active && touch.was_active) set_controller_mask(0);
            touch.was_active = any_active;
        }
    }
    if (touch_reset_requested) {
        int i;
        while (read(touch.fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) { }
        for (i = 0; i < MAX_TOUCH_POINTS; i++) touch.points[i].active = 0;
        touch.was_active = 0;
        release_controller();
        touch_reset_requested = 0;
    }
}

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t process_cpu_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}



static void report_snes_performance(void) {
    uint64_t now, elapsed, cpu_elapsed;
    double emu_fps, display_fps, cpu_percent;
    if (perf_core_frames < 120 || !perf_window_start_ns) return;
    now = monotonic_ns(); elapsed = now - perf_window_start_ns;
    if (!elapsed) return;
    emu_fps = (double)perf_core_frames * 1e9 / (double)elapsed;
    display_fps = (double)perf_render_frames * 1e9 / (double)elapsed;
    cpu_elapsed = perf_cpu_start_ns ? process_cpu_ns() - perf_cpu_start_ns : 0;
    cpu_percent = (double)cpu_elapsed * 100.0 / (double)elapsed;
    fprintf(stderr, "SNES PERF: emu=%.2f fps display=%.2f fps target=%d mode=%s process-cpu=%.1f%% core=%.3f ms/frame video-copy=%.3f ms/frame scale+dither=%.3f ms/display fb-copy=%.3f ms/display present=%.3f ms/display\n",
            emu_fps, display_fps, max_fps, fbink_mode ? "FBInk" : "GTK2", cpu_percent,
            (double)perf_core_ns / perf_core_frames / 1e6,
            (double)perf_video_callback_ns / perf_core_frames / 1e6,
            perf_render_frames ? (double)perf_render_ns / perf_render_frames / 1e6 : 0.0,
            perf_render_frames ? (double)perf_blit_ns / perf_render_frames / 1e6 : 0.0,
            perf_render_frames ? (double)perf_refresh_ns / perf_render_frames / 1e6 : 0.0);
    fflush(stderr);
    perf_core_ns = perf_video_callback_ns = perf_render_ns = 0;
    perf_blit_ns = perf_refresh_ns = 0;
    perf_core_frames = perf_render_frames = 0;
    perf_window_start_ns = now; perf_cpu_start_ns = process_cpu_ns();
}

/*
 * Keep GTK's main loop alive while the NES core runs. The old implementation
 * ran a blocking while-loop plus nanosleep after the picker returned; that
 * starved GTK/X11 and made the device appear frozen after selecting a ROM.
 * Run one core frame per timer callback; display pacing is independently capped by the user's FPS setting.
 */
static gboolean game_tick(gpointer user_data) {
    uint64_t frame_start, frame_ns = 0, now;
    (void)user_data;
    if (quitting || !in_game) return FALSE;
    poll_touch();
    if (quitting || !in_game) { if (gtk_main_level() > 0) gtk_main_quit(); return FALSE; }
    if (paused) return TRUE;
    now = monotonic_ns();
    if (next_game_update_ns && now < next_game_update_ns) return TRUE;
    frame_start = now;
    if (active_system == SYSTEM_NES && nes) frame_ns = xnes_step_frame(nes);
    else if (active_system == SYSTEM_SNES) {
        uint64_t core_ns = 0, video_ns = 0;
        if (!snes_core_run_frame()) { exit_game(); return FALSE; }
        snes_core_get_last_timing(&core_ns, &video_ns);
        if (!perf_window_start_ns) { perf_window_start_ns = frame_start; perf_cpu_start_ns = process_cpu_ns(); }
        perf_core_ns += core_ns; perf_video_callback_ns += video_ns; perf_core_frames++;
        frame_ns = snes_core_frame_time_ns();
    } else return FALSE;
    if (frame_ns == 0 || frame_ns > 50000000ULL) {
        if (frame_ns == 0) frame_ns = 16666667ULL;
        if (frame_ns > 50000000ULL) frame_ns = 50000000ULL;
    }
    now = monotonic_ns();
    if (!next_display_update_ns || now >= next_display_update_ns) {
        render_game(0);
        next_display_update_ns = now + (1000000000ULL / (uint64_t)MAX(DISPLAY_FPS_MIN, MIN(max_fps, DISPLAY_FPS_MAX)));
        now = monotonic_ns();
    }
    report_snes_performance();
    next_game_update_ns = frame_start + frame_ns;
    if (next_game_update_ns < now) next_game_update_ns = now;
    return in_game && !quitting;
}

/*
 * Enter the GTK/GLib main loop before presenting the first frame. GTK2 mode
 * displays through a fullscreen drawing area; FBInk mode uses direct refreshes.
 */
static gboolean begin_game_display(gpointer user_data) {
    uint64_t initial_frame_ns = 0;
    (void)user_data;
    if (!in_game || quitting) { if (gtk_main_level() > 0) gtk_main_quit(); return FALSE; }
    if (active_system == SYSTEM_NES && nes) initial_frame_ns = xnes_step_frame(nes);
    else if (active_system == SYSTEM_SNES) {
        if (!snes_core_run_frame()) { exit_game(); return FALSE; }
        initial_frame_ns = snes_core_frame_time_ns();
    }
    if (initial_frame_ns == 0 || initial_frame_ns > 50000000ULL) initial_frame_ns = 16666667ULL;
    draw_game_ui();
    fprintf(stderr, "KindleHF: initial UI composed; mode=%s max_fps=%d\n", fbink_mode ? "FBInk" : "GTK2", max_fps);
    fflush(stderr);
    render_game(1);
    if (!fbink_mode && game_window) {
        gtk_widget_show_all(game_window);
        gtk_window_fullscreen(GTK_WINDOW(game_window));
        gtk_widget_queue_draw(game_drawing_area);
    }
    next_game_update_ns = monotonic_ns() + initial_frame_ns;
    next_display_update_ns = monotonic_ns() + (1000000000ULL / (uint64_t)MAX(DISPLAY_FPS_MIN, MIN(max_fps, DISPLAY_FPS_MAX)));
    g_timeout_add(2, game_tick, NULL);
    return FALSE;
}

static void on_open_game_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    (void)user_data;
    picker_requested = 1;
    if (gtk_main_level() > 0) gtk_main_quit();
}

static void on_quit_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    (void)user_data;
    quitting = 1;
    if (gtk_main_level() > 0) gtk_main_quit();
}

static gboolean on_main_window_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data) {
    (void)widget;
    (void)event;
    (void)user_data;
    quitting = 1;
    if (gtk_main_level() > 0) gtk_main_quit();
    return TRUE;
}

static void on_fullscreen_toggled(GtkToggleButton *button, gpointer user_data) {
    GtkWindow *window = GTK_WINDOW(user_data);
    if (gtk_toggle_button_get_active(button)) gtk_window_fullscreen(window);
    else gtk_window_unfullscreen(window);
}


static const char *display_settings_path(void) {
    const char *override = getenv("KINDLEHF_SETTINGS_PATH");
    return (override && *override) ? override : SETTINGS_PATH;
}

static void release_framebuffer_memory(void) {
    if (!fb_mem) return;
#ifdef KINDLEHF_VIRTUAL_DEVICE
    free(fb_mem);
#else
    munmap(fb_mem, fb_mem_len);
#endif
    fb_mem = NULL;
}

static void load_display_settings(void) {
    GKeyFile *key_file = g_key_file_new();
    GError *error = NULL;
    int settings_version = 0;
    if (g_key_file_load_from_file(key_file, display_settings_path(), G_KEY_FILE_KEEP_COMMENTS, &error)) {
        settings_version = g_key_file_get_integer(key_file, "General", "settings_version", &error);
        if (error) { g_clear_error(&error); settings_version = 0; }
        if (settings_version >= 2) {
            fbink_mode = g_key_file_get_boolean(key_file, "General", "fbink_mode", &error) ? 1 : 0;
            if (error) { g_clear_error(&error); fbink_mode = 1; }
            max_fps = g_key_file_get_integer(key_file, "General", "max_fps", &error);
            if (error) { g_clear_error(&error); max_fps = 30; }
        } else {
            fbink_mode = 1;
            max_fps = 30;
            fprintf(stderr, "KindleHF: migrating old display settings to safe FBInk default\n");
        }
    } else if (error) {
        g_clear_error(&error);
    }
    if (max_fps < DISPLAY_FPS_MIN || max_fps > DISPLAY_FPS_MAX) max_fps = 30;
    g_key_file_free(key_file);
    fprintf(stderr, "KindleHF: display settings mode=%s max_fps=%d\n",
            fbink_mode ? "FBInk" : "GTK2", max_fps);
    fflush(stderr);
}

static int save_display_settings(void) {
    FILE *file;
    int failed = 0;
    file = fopen(display_settings_path(), "w");
    if (!file) {
        fprintf(stderr, "KindleHF: cannot save display settings to %s: %s\n",
                display_settings_path(), strerror(errno));
        fflush(stderr);
        return -1;
    }
    if (fprintf(file, "[General]\nsettings_version=2\nfbink_mode=%s\nmax_fps=%d\n",
                fbink_mode ? "true" : "false", max_fps) < 0)
        failed = 1;
    if (fflush(file) != 0) failed = 1;
    if (fsync(fileno(file)) != 0) failed = 1;
    if (fclose(file) != 0) failed = 1;
    if (failed) {
        fprintf(stderr, "KindleHF: display settings write failed for %s: %s\n",
                SETTINGS_PATH, strerror(errno));
        fflush(stderr);
        return -1;
    }
    fprintf(stderr, "KindleHF: saved display settings mode=%s max_fps=%d to %s\n",
            fbink_mode ? "FBInk" : "GTK2", max_fps, display_settings_path());
    fflush(stderr);
    return 0;
}

static void on_fps_scale_changed(GtkRange *range, gpointer user_data) {
    char value[32];
    snprintf(value, sizeof(value), "%d FPS", (int)(gtk_range_get_value(range) + 0.5));
    gtk_label_set_text(GTK_LABEL(user_data), value);
}
static GtkWidget *main_home_view, *main_settings_view;
static GtkWidget *main_settings_fbink_check, *main_settings_fps_scale;
static GtkWidget *main_settings_fps_value, *main_settings_status;

static gboolean refresh_main_launcher(gpointer user_data) {
    FBInkConfig cfg = fb_cfg;
    (void)user_data;
    if (!in_game && fbfd >= 0 && main_window && GTK_WIDGET_VISIBLE(main_window)) {
        cfg.wfm_mode = WFM_GC16;
        cfg.is_flashing = false;
        /* Queue the e-ink refresh but do not block GTK's event loop waiting
           for a full-panel GC16 waveform to finish. */
        (void)fbink_refresh(fbfd, 0U, 0U, (uint32_t)screen_w,
                            (uint32_t)screen_h, &cfg);
    }
    return FALSE;
}

static void show_main_home_view(void) {
    if (!main_home_view || !main_settings_view) return;
    gtk_widget_set_no_show_all(main_settings_view, TRUE);
    gtk_widget_hide(main_settings_view);
    gtk_widget_show_all(main_home_view);
    if (main_window) gtk_widget_queue_draw(main_window);
    g_timeout_add(150, refresh_main_launcher, NULL);
}

static void on_main_settings_cancel(GtkButton *button, gpointer user_data) {
    (void)button;
    (void)user_data;
    /* Draft values are separate from live settings; Cancel never writes them. */
    show_main_home_view();
    fprintf(stderr, "KindleHF: launcher display settings cancelled\n");
    fflush(stderr);
}

static void on_main_settings_apply(GtkButton *button, gpointer user_data) {
    int old_fbink_mode = fbink_mode, old_max_fps = max_fps;
    (void)button;
    (void)user_data;

    if (!main_settings_fbink_check || !main_settings_fps_scale) return;
    fbink_mode = gtk_toggle_button_get_active(
        GTK_TOGGLE_BUTTON(main_settings_fbink_check)) ? 1 : 0;
    max_fps = (int)(gtk_range_get_value(
        GTK_RANGE(main_settings_fps_scale)) + 0.5);
    if (max_fps < DISPLAY_FPS_MIN) max_fps = DISPLAY_FPS_MIN;
    if (max_fps > DISPLAY_FPS_MAX) max_fps = DISPLAY_FPS_MAX;

    if (save_display_settings() != 0) {
        fbink_mode = old_fbink_mode;
        max_fps = old_max_fps;
        gtk_label_set_text(GTK_LABEL(main_settings_status),
            "SAVE FAILED: check /mnt/us/nes is writable");
        fprintf(stderr, "KindleHF: launcher settings Apply failed; previous values restored\n");
        fflush(stderr);
        return;
    }

    gtk_label_set_text(GTK_LABEL(main_settings_status), "Saved successfully");
    fprintf(stderr, "KindleHF: launcher settings applied mode=%s max_fps=%d\n",
            fbink_mode ? "FBInk" : "GTK2", max_fps);
    fflush(stderr);
    g_timeout_add(150, refresh_main_launcher, NULL);
}

static void on_options_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    (void)user_data;
    if (!main_home_view || !main_settings_view) return;

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(main_settings_fbink_check),
                                 fbink_mode != 0);
    gtk_range_set_value(GTK_RANGE(main_settings_fps_scale), max_fps);
    gtk_label_set_text(GTK_LABEL(main_settings_status), "");
    gtk_widget_hide(main_home_view);
    gtk_widget_set_no_show_all(main_settings_view, FALSE);
    gtk_widget_show_all(main_settings_view);
    gtk_widget_set_no_show_all(main_settings_view, TRUE);
    gtk_widget_grab_focus(main_settings_fbink_check);
    if (main_window) gtk_widget_queue_draw(main_window);
    g_timeout_add(150, refresh_main_launcher, NULL);
    fprintf(stderr, "KindleHF: launcher display settings page opened\n");
    fflush(stderr);
}

static GtkWidget *create_game_window(void) {
    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *area = gtk_drawing_area_new();
    gtk_window_set_title(GTK_WINDOW(window), "L:A_N:application_ID:kindlehf_PC:N");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(window), screen_w, screen_h);
    gtk_widget_set_size_request(area, screen_w, screen_h);
    gtk_widget_set_app_paintable(area, TRUE);
    gtk_container_add(GTK_CONTAINER(window), area);
    g_signal_connect(area, "expose-event", G_CALLBACK(on_game_expose), NULL);
    g_signal_connect(window, "delete-event", G_CALLBACK(on_game_window_delete), NULL);
    game_drawing_area = area;
    return window;
}

static GtkWidget *create_main_window(void) {
    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *vbox = gtk_vbox_new(FALSE, 8);
    GtkWidget *toolbar = gtk_hbutton_box_new();
    GtkWidget *open_button = gtk_button_new_with_label("Open Game");
    GtkWidget *options_button = gtk_button_new_with_label("Options");
    GtkWidget *fullscreen_button = gtk_toggle_button_new_with_label("Fullscreen");
    GtkWidget *quit_button = gtk_button_new_with_label("Quit");
    GtkWidget *welcome = gtk_label_new("KindleHF Emulator\n\nTap Open Game to choose a .nes or SNES ROM. Use Options to adjust display mode and FPS.");
    GtkWidget *settings_title, *settings_description, *settings_buttons;
    GtkWidget *apply_button, *cancel_button, *fps_title;

    gtk_window_set_title(GTK_WINDOW(window), "KindleHF - Launcher");
    gtk_window_set_default_size(GTK_WINDOW(window), 600, 760);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);
    gtk_button_box_set_layout(GTK_BUTTON_BOX(toolbar), GTK_BUTTONBOX_CENTER);
    gtk_box_set_spacing(GTK_BOX(toolbar), 6);

    main_home_view = gtk_vbox_new(FALSE, 8);
    gtk_box_pack_start(GTK_BOX(toolbar), open_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), options_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), fullscreen_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), quit_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(main_home_view), toolbar, FALSE, FALSE, 0);
    gtk_label_set_justify(GTK_LABEL(welcome), GTK_JUSTIFY_CENTER);
    gtk_misc_set_alignment(GTK_MISC(welcome), 0.5f, 0.5f);
    gtk_box_pack_start(GTK_BOX(main_home_view), welcome, TRUE, TRUE, 0);

    /* Settings are an in-place page, not a separate modal window. This avoids
       Kindle's missing GTK stock-icon theme and modal-window refresh/focus bugs. */
    main_settings_view = gtk_vbox_new(FALSE, 12);
    settings_title = gtk_label_new("DISPLAY SETTINGS");
    settings_description = gtk_label_new(
        "Choose the display renderer and maximum refresh rate.\n"
        "FBInk is faster but may show more ghosting. GTK2 uses normal Kindle window updates.");
    gtk_label_set_line_wrap(GTK_LABEL(settings_description), TRUE);
    gtk_label_set_justify(GTK_LABEL(settings_description), GTK_JUSTIFY_CENTER);
    gtk_box_pack_start(GTK_BOX(main_settings_view), settings_title, FALSE, FALSE, 16);
    gtk_box_pack_start(GTK_BOX(main_settings_view), settings_description, FALSE, FALSE, 12);

    main_settings_fbink_check = gtk_check_button_new_with_label(
        "Use FBInk direct framebuffer mode (faster, more ghosting)");
    gtk_box_pack_start(GTK_BOX(main_settings_view), main_settings_fbink_check,
                       FALSE, FALSE, 10);

    fps_title = gtk_label_new("Maximum display FPS");
    gtk_box_pack_start(GTK_BOX(main_settings_view), fps_title, FALSE, FALSE, 4);
    main_settings_fps_scale = gtk_hscale_new_with_range(
        DISPLAY_FPS_MIN, DISPLAY_FPS_MAX, 1);
    gtk_scale_set_digits(GTK_SCALE(main_settings_fps_scale), 0);
    gtk_scale_set_draw_value(GTK_SCALE(main_settings_fps_scale), FALSE);
    gtk_range_set_value(GTK_RANGE(main_settings_fps_scale), max_fps);
    gtk_box_pack_start(GTK_BOX(main_settings_view), main_settings_fps_scale,
                       FALSE, FALSE, 4);
    main_settings_fps_value = gtk_label_new("");
    on_fps_scale_changed(GTK_RANGE(main_settings_fps_scale), main_settings_fps_value);
    g_signal_connect(main_settings_fps_scale, "value-changed",
                     G_CALLBACK(on_fps_scale_changed), main_settings_fps_value);
    gtk_box_pack_start(GTK_BOX(main_settings_view), main_settings_fps_value,
                       FALSE, FALSE, 4);

    main_settings_status = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(main_settings_view), main_settings_status,
                       FALSE, FALSE, 4);
    settings_buttons = gtk_hbutton_box_new();
    gtk_button_box_set_layout(GTK_BUTTON_BOX(settings_buttons), GTK_BUTTONBOX_CENTER);
    gtk_box_set_spacing(GTK_BOX(settings_buttons), 12);
    cancel_button = gtk_button_new_with_label("Cancel");
    apply_button = gtk_button_new_with_label("Apply");
    gtk_box_pack_start(GTK_BOX(settings_buttons), cancel_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(settings_buttons), apply_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(main_settings_view), settings_buttons, FALSE, FALSE, 14);

    gtk_box_pack_start(GTK_BOX(vbox), main_home_view, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), main_settings_view, TRUE, TRUE, 0);
    gtk_widget_set_no_show_all(main_settings_view, TRUE);
    gtk_widget_hide(main_settings_view);
    gtk_container_add(GTK_CONTAINER(window), vbox);

    g_signal_connect(open_button, "clicked", G_CALLBACK(on_open_game_clicked), NULL);
    g_signal_connect(options_button, "clicked", G_CALLBACK(on_options_clicked), NULL);
    g_signal_connect(fullscreen_button, "toggled", G_CALLBACK(on_fullscreen_toggled), window);
    g_signal_connect(quit_button, "clicked", G_CALLBACK(on_quit_clicked), NULL);
    g_signal_connect(cancel_button, "clicked", G_CALLBACK(on_main_settings_cancel), NULL);
    g_signal_connect(apply_button, "clicked", G_CALLBACK(on_main_settings_apply), NULL);
    g_signal_connect(window, "delete-event", G_CALLBACK(on_main_window_delete), NULL);
    return window;
}

static gboolean poll_quit_signal(gpointer user_data) {
    (void)user_data;
    if (quitting) {
        if (gtk_main_level() > 0) gtk_main_quit();
        return FALSE;
    }
    return TRUE;
}

int main(int argc, char **argv) {
    const char *browse_root = getenv("KINDLEHF_BROWSE_ROOT");
    const char *start_dir;
    char resolved_start[MAX_PATH_LEN];

    fprintf(stderr, "NES: starting native GTK2 frontend\n");
    fflush(stderr);
    if (!gtk_init_check(&argc, &argv)) {
        fprintf(stderr, "GTK2 initialization failed; check DISPLAY and Kindle X11 environment\n");
        return 4;
    }
    gdk_rgb_init();
    if (!browse_root || !*browse_root) browse_root = BROWSE_ROOT_DEFAULT;
    start_dir = (argc > 1) ? argv[1] : browse_root;
    if (!realpath(browse_root, root_dir) ||
        !realpath(start_dir, resolved_start) ||
        !path_within_root(resolved_start, root_dir)) {
        fprintf(stderr, "Cannot initialize ROM picker under %s\n", browse_root);
        return 2;
    }
    if (snprintf(current_dir, sizeof(current_dir), "%s", resolved_start) >= (int)sizeof(current_dir)) return 2;
#ifndef KINDLEHF_VIRTUAL_DEVICE
    mkdir("/mnt/us/nes", 0755);
    mkdir("/mnt/us/nes/saves", 0755);
#endif
    load_display_settings();
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    memset(&fb_cfg, 0, sizeof(fb_cfg));
    fb_cfg.is_quiet = true;
    fb_cfg.ignore_alpha = true;
    fb_cfg.wfm_mode = WFM_GC16;
    fbfd = fbink_open();
    if (fbfd < 0 || fbink_init(fbfd, &fb_cfg) < 0) {
        fprintf(stderr, "FBInk initialization failed: %s\n", strerror(errno));
        return 2;
    }
    memset(&fb_state, 0, sizeof(fb_state));
    fbink_get_state(&fb_cfg, &fb_state);
#ifdef KINDLEHF_VIRTUAL_DEVICE
    screen_w = 600;
    screen_h = 800;
    fb_state.view_width = (uint32_t)screen_w;
    fb_state.view_height = (uint32_t)screen_h;
    fb_state.screen_width = (uint32_t)screen_w;
    fb_state.screen_height = (uint32_t)screen_h;
    fb_state.bpp = 8;
    fb_line_length = (uint32_t)screen_w;
    fb_xoffset = fb_yoffset = 0;
    fb_mem_len = (size_t)screen_w * (size_t)screen_h;
    fb_mem = (uint8_t *)calloc(1, fb_mem_len);
    if (!fb_mem) {
        fprintf(stderr, "VKindle: cannot allocate virtual 8-bit framebuffer\n");
        fbink_close(fbfd);
        return 2;
    }
    fprintf(stderr, "VKindle: virtual Kindle Basic 10th Gen framebuffer 600x800 8bpp\n");
    fflush(stderr);
#else
    screen_w = (int)fb_state.view_width;
    screen_h = (int)fb_state.view_height;
    if (screen_w < 200 || screen_h < 300) {
        screen_w = (int)fb_state.screen_width;
        screen_h = (int)fb_state.screen_height;
    }
    if (screen_w < 200 || screen_h < 300) {
        fprintf(stderr, "Could not determine framebuffer dimensions\n");
        fbink_close(fbfd);
        return 2;
    }

    {
        struct fb_fix_screeninfo finfo;
        struct fb_var_screeninfo vinfo;
        memset(&finfo, 0, sizeof(finfo));
        memset(&vinfo, 0, sizeof(vinfo));
        if (ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0 ||
            ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
            fprintf(stderr, "NES: framebuffer info query failed: %s\n", strerror(errno));
            fbink_close(fbfd);
            return 2;
        }
        if (vinfo.bits_per_pixel != 8 || fb_state.bpp != 8 ||
            finfo.line_length == 0 || finfo.smem_len == 0) {
            fprintf(stderr, "NES: unsupported framebuffer format: vinfo=%u bpp, FBInk=%u bpp, stride=%u, memory=%u\n",
                    vinfo.bits_per_pixel, fb_state.bpp, finfo.line_length, finfo.smem_len);
            fbink_close(fbfd);
            return 2;
        }
        fb_line_length = finfo.line_length;
        fb_xoffset = vinfo.xoffset + fb_state.view_hori_origin;
        fb_yoffset = vinfo.yoffset + fb_state.view_vert_origin;
        fb_mem_len = finfo.smem_len;
        if ((uint64_t)fb_xoffset + (uint32_t)screen_w > fb_line_length) {
            fprintf(stderr, "NES: framebuffer stride too small for view (%u + %d > %u)\n",
                    fb_xoffset, screen_w, fb_line_length);
            fbink_close(fbfd);
            return 2;
        }
        fb_mem = (uint8_t *)mmap(NULL, fb_mem_len, PROT_READ | PROT_WRITE,
                                 MAP_SHARED, fbfd, 0);
        if (fb_mem == MAP_FAILED) {
            fb_mem = NULL;
            fprintf(stderr, "NES: framebuffer mmap failed: %s\n", strerror(errno));
            fbink_close(fbfd);
            return 2;
        }
        fprintf(stderr, "NES: framebuffer mapped %dx%d 8bpp stride=%u bytes=%lu offset=%u,%u inverted=%d\n",
                screen_w, screen_h, fb_line_length, (unsigned long)fb_mem_len,
                fb_xoffset, fb_yoffset, fb_state.inverted_grayscale);
        fprintf(stderr, "NES: framebuffer mapped; FBInk direct is the default renderer, GTK2 is optional\n");
        fflush(stderr);
    }
#endif
    screen_buf = (uint8_t *)malloc((size_t)screen_w * screen_h);
    if (!screen_buf) { release_framebuffer_memory(); fbink_close(fbfd); return 2; }
    /* Reserve a clean top toolbar and a separate bottom controller zone.
       The old fallback moved the game to y=30, causing it to overwrite the
       lower half of BACK/MENU/PAUSE on a 600x800 Kindle screen. */
    update_game_viewport(256, 240);
    game_buf = (uint8_t *)malloc((size_t)screen_w * screen_h);
    if (!game_buf) { free(screen_buf); release_framebuffer_memory(); fbink_close(fbfd); return 2; }

    main_window = create_main_window();
    game_window = create_game_window();
    fprintf(stderr, "NES: main window ready; waiting for Open Game\n");
    fflush(stderr);
    g_timeout_add(100, poll_quit_signal, NULL);
#ifdef KINDLEHF_VIRTUAL_DEVICE
    {
        const char *test_rom = getenv("KINDLEHF_TEST_ROM");
        if (test_rom && *test_rom) {
            char test_error[256];
            fprintf(stderr, "VKindle: auto-launching test ROM %s\n", test_rom);
            fflush(stderr);
            if (load_rom_path(test_rom, test_error, sizeof(test_error)) != 0) {
                fprintf(stderr, "VKindle: test ROM load failed: %s\n", test_error);
                fflush(stderr);
                quitting = 1;
            } else if (open_touch_device() < 0) {
                fprintf(stderr, "VKindle: cannot initialize virtual touch input\n");
                fflush(stderr);
                quitting = 1;
            } else {
                gtk_widget_hide(main_window);
                touch.was_active = 0;
                next_game_update_ns = 0;
                g_idle_add(begin_game_display, NULL);
                gtk_main();
            }
        } else
#endif
    while (!quitting) {
        if (!in_game) {
            char *rom_path;
            char rom_error[256];
            picker_requested = 0;
            gtk_widget_show_all(main_window);
            gtk_main();
            if (quitting) break;
            if (!picker_requested) continue;

            rom_path = nes_file_picker_run(GTK_WINDOW(main_window), root_dir,
                                           current_dir, sizeof(current_dir));
            if (!rom_path) {
                fprintf(stderr, "NES: ROM picker closed without a selection\n");
                fflush(stderr);
                continue;
            }
            fprintf(stderr, "NES: picker selected ROM=%s\n", rom_path);
            fflush(stderr);
            if (load_rom_path(rom_path, rom_error, sizeof(rom_error)) != 0) {
                fprintf(stderr, "NES: cannot start selected ROM: %s\n",
                        rom_error[0] ? rom_error : "unknown error");
                fflush(stderr);
                show_plain_error_dialog(GTK_WINDOW(main_window),
                                        rom_error[0] ? rom_error : "Unable to load this ROM.");
                free(rom_path);
                continue;
            }
            fprintf(stderr, "NES: selected ROM=%s\n", rom_path);
            fflush(stderr);
            free(rom_path);
            if (open_touch_device() < 0) {
                unload_game_core();
                in_game = 0;
                fprintf(stderr, "KindleHF: touchscreen discovery failed; game launch cancelled\\n");
                fflush(stderr);
                show_plain_error_dialog(GTK_WINDOW(main_window),
                                        "Touch input was not found. The game cannot start.");
                continue;
            }
            gtk_widget_hide(main_window);
            if (game_window) gtk_widget_hide(game_window);
            touch.was_active = 0;
            next_game_update_ns = 0;
            fprintf(stderr, "NES: game core ready; scheduling initial UI refresh after GTK main loop starts\n");
            fflush(stderr);
            g_idle_add(begin_game_display, NULL);
            gtk_main();
        }
    }

#ifdef KINDLEHF_VIRTUAL_DEVICE
    }
#endif

    release_controller();
    unload_game_core();
    if (touch.fd >= 0) close(touch.fd);
    if (game_window) gtk_widget_destroy(game_window);
    if (main_window) gtk_widget_destroy(main_window);
    fbink_cls(fbfd, &fb_cfg, NULL, false);
    release_framebuffer_memory();
    fbink_close(fbfd);
    free(game_buf);
    free(screen_buf);
    return 0;
}
