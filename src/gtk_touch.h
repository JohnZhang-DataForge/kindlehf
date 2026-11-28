#ifndef NES_GTK_TOUCH_H
#define NES_GTK_TOUCH_H

#include <gtk/gtk.h>

typedef struct {
    GtkWidget *pressed_widget;
    GtkWidget *pressed_toplevel;
    int last_x;
    int last_y;
    int active;
} NesGtkTouch;

enum {
    NES_GTK_TOUCH_DOWN = 1,
    NES_GTK_TOUCH_MOVE = 2,
    NES_GTK_TOUCH_UP = 3
};

void nes_gtk_touch_init(NesGtkTouch *touch);
void nes_gtk_touch_reset(NesGtkTouch *touch);
void nes_gtk_touch_feed(NesGtkTouch *touch, int phase, int screen_x, int screen_y,
                        int framebuffer_width, int framebuffer_height);

#endif
