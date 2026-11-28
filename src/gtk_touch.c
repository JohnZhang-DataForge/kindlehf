#include "gtk_touch.h"

#include <limits.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    GtkWidget *toplevel;
    GtkWidget *best;
    gint x;
    gint y;
    gint best_depth;
} HitTest;

static gboolean widget_is_touch_target(GtkWidget *widget) {
    return GTK_IS_BUTTON(widget) || GTK_IS_RANGE(widget) ||
           GTK_IS_TREE_VIEW(widget);
}

/* gtk_container_forall's callback has no depth parameter; recurse via this
 * small adapter so the deepest interactive child wins. */
typedef struct {
    HitTest *hit;
    gint depth;
} ChildWalk;

static void find_target(GtkWidget *widget, HitTest *hit, gint depth);

static void hit_test_child(GtkWidget *child, gpointer user_data) {
    ChildWalk *walk = (ChildWalk *)user_data;
    find_target(child, walk->hit, walk->depth);
}

static void find_target(GtkWidget *widget, HitTest *hit, gint depth) {
    GtkAllocation allocation;
    gint x, y;
    ChildWalk walk;

    if (!GTK_WIDGET_VISIBLE(widget) || !GTK_WIDGET_MAPPED(widget) ||
        !GTK_WIDGET_IS_SENSITIVE(widget))
        return;
    if (!gtk_widget_translate_coordinates(hit->toplevel, widget,
                                          hit->x, hit->y, &x, &y))
        return;
    gtk_widget_get_allocation(widget, &allocation);
    if (x < 0 || y < 0 || x >= allocation.width || y >= allocation.height)
        return;

    if (widget_is_touch_target(widget) && depth >= hit->best_depth) {
        hit->best = widget;
        hit->best_depth = depth;
    }
    if (!GTK_IS_CONTAINER(widget)) return;

    walk.hit = hit;
    walk.depth = depth + 1;
    gtk_container_forall(GTK_CONTAINER(widget), hit_test_child, &walk);
}

static GtkWidget *find_toplevel_at(gint root_x, gint root_y,
                                   gint *origin_x, gint *origin_y) {
    GList *windows = gtk_window_list_toplevels();
    GList *it;
    GtkWidget *best = NULL;
    gint best_modal = -1;
    gint64 best_area = G_MAXINT64;
    gint best_x = 0, best_y = 0;

    for (it = windows; it; it = it->next) {
        GtkWidget *widget = GTK_WIDGET(it->data);
        GdkWindow *gdk_window;
        gint x, y, width = 0, height = 0;
        gint modal;
        gint64 area;

        if (!GTK_IS_WINDOW(widget) || !GTK_WIDGET_VISIBLE(widget) ||
            !GTK_WIDGET_MAPPED(widget))
            continue;
        gdk_window = gtk_widget_get_window(widget);
        if (!gdk_window) continue;
        gdk_window_get_origin(gdk_window, &x, &y);
        gdk_drawable_get_size(GDK_DRAWABLE(gdk_window), &width, &height);
        if (width <= 0 || height <= 0 ||
            root_x < x || root_y < y || root_x >= x + width || root_y >= y + height)
            continue;

        modal = gtk_window_get_modal(GTK_WINDOW(widget)) ? 1 : 0;
        area = (gint64)width * height;
        if (!best || modal > best_modal ||
            (modal == best_modal && area < best_area)) {
            best = widget;
            best_modal = modal;
            best_area = area;
            best_x = x;
            best_y = y;
        }
    }
    g_list_free(windows);

    if (best) {
        if (origin_x) *origin_x = best_x;
        if (origin_y) *origin_y = best_y;
    }
    return best;
}

static GtkWidget *find_target_at(GtkWidget *toplevel, gint x, gint y) {
    HitTest hit;
    memset(&hit, 0, sizeof(hit));
    hit.toplevel = toplevel;
    hit.x = x;
    hit.y = y;
    hit.best_depth = -1;
    find_target(toplevel, &hit, 0);
    return hit.best;
}

static gboolean widget_local_point(GtkWidget *toplevel, GtkWidget *widget,
                                   gint root_x, gint root_y,
                                   gint *local_x, gint *local_y) {
    return gtk_widget_translate_coordinates(toplevel, widget,
                                            root_x, root_y, local_x, local_y);
}

static void send_tree_event(GtkWidget *widget, GdkEventType type,
                            gint x, gint y, guint state) {
    GdkEvent *event;
    GdkWindow *window;

    if (!widget || !GTK_WIDGET_REALIZED(widget)) return;
    window = gtk_widget_get_window(widget);
    if (!window) return;

    event = gdk_event_new(type);
    if (type == GDK_BUTTON_PRESS || type == GDK_BUTTON_RELEASE) {
        event->button.window = g_object_ref(window);
        event->button.send_event = TRUE;
        event->button.time = GDK_CURRENT_TIME;
        event->button.x = x;
        event->button.y = y;
        event->button.state = state;
        event->button.button = 1;
    } else if (type == GDK_MOTION_NOTIFY) {
        event->motion.window = g_object_ref(window);
        event->motion.send_event = TRUE;
        event->motion.time = GDK_CURRENT_TIME;
        event->motion.x = x;
        event->motion.y = y;
        event->motion.state = state | GDK_BUTTON1_MASK;
        event->motion.is_hint = FALSE;
    }
    gtk_widget_event(widget, event);
    gdk_event_free(event);
}

static unsigned touch_debug_events;

static void touch_debug(const char *action, GtkWidget *widget,
                        gint x, gint y) {
    if (touch_debug_events >= 160) return;
    fprintf(stderr, "NES: gtk-touch %s widget=%s x=%d y=%d\\n",
            action, widget ? G_OBJECT_TYPE_NAME(widget) : "(none)", x, y);
    fflush(stderr);
    touch_debug_events++;
}

static gboolean widget_contains_point(GtkWidget *toplevel, GtkWidget *widget,
                                      gint root_x, gint root_y,
                                      gint *local_x, gint *local_y) {
    GtkAllocation allocation;
    if (!widget_local_point(toplevel, widget, root_x, root_y,
                            local_x, local_y))
        return FALSE;
    gtk_widget_get_allocation(widget, &allocation);
    return *local_x >= 0 && *local_y >= 0 &&
           *local_x < allocation.width && *local_y < allocation.height;
}

static void update_range(GtkWidget *widget, gint local_x) {
    GtkAllocation allocation;
    GtkAdjustment *adjustment;
    gdouble fraction, lower, upper;

    gtk_widget_get_allocation(widget, &allocation);
    if (allocation.width <= 1) return;
    adjustment = gtk_range_get_adjustment(GTK_RANGE(widget));
    if (!adjustment) return;
    fraction = (gdouble)local_x / (gdouble)(allocation.width - 1);
    fraction = CLAMP(fraction, 0.0, 1.0);
    lower = gtk_adjustment_get_lower(adjustment);
    upper = gtk_adjustment_get_upper(adjustment) -
            gtk_adjustment_get_page_size(adjustment);
    if (upper < lower) upper = lower;
    gtk_range_set_value(GTK_RANGE(widget), lower + fraction * (upper - lower));
}

void nes_gtk_touch_init(NesGtkTouch *touch) {
    if (touch) memset(touch, 0, sizeof(*touch));
}

void nes_gtk_touch_reset(NesGtkTouch *touch) {
    if (!touch) return;
    if (touch->pressed_widget) g_object_unref(touch->pressed_widget);
    if (touch->pressed_toplevel) g_object_unref(touch->pressed_toplevel);
    memset(touch, 0, sizeof(*touch));
}

void nes_gtk_touch_feed(NesGtkTouch *touch, int phase, int screen_x, int screen_y,
                        int framebuffer_width, int framebuffer_height) {
    GdkScreen *screen;
    gint root_width, root_height;
    gint root_x, root_y, origin_x = 0, origin_y = 0;
    GtkWidget *toplevel, *target;
    gint local_x = 0, local_y = 0;

    if (!touch || framebuffer_width <= 0 || framebuffer_height <= 0) return;
    screen = gdk_screen_get_default();
    if (!screen) return;
    root_width = gdk_screen_get_width(screen);
    root_height = gdk_screen_get_height(screen);
    if (root_width <= 0 || root_height <= 0) return;

    root_x = (gint)(((gint64)screen_x * root_width) / framebuffer_width);
    root_y = (gint)(((gint64)screen_y * root_height) / framebuffer_height);

    if (phase == NES_GTK_TOUCH_DOWN) {
        nes_gtk_touch_reset(touch);
        toplevel = find_toplevel_at(root_x, root_y, &origin_x, &origin_y);
        if (!toplevel) {
            touch_debug("down-no-window", NULL, root_x, root_y);
            return;
        }
        target = find_target_at(toplevel, root_x - origin_x, root_y - origin_y);
        if (!target) {
            touch_debug("down-no-target", toplevel, root_x, root_y);
            return;
        }
        touch->pressed_widget = g_object_ref(target);
        touch->pressed_toplevel = g_object_ref(toplevel);
        touch->active = 1;
        touch->last_x = screen_x;
        touch->last_y = screen_y;
        touch_debug("down", target, root_x - origin_x, root_y - origin_y);

        if (GTK_IS_TREE_VIEW(target) &&
            widget_local_point(toplevel, target, root_x - origin_x,
                               root_y - origin_y, &local_x, &local_y))
            send_tree_event(target, GDK_BUTTON_PRESS, local_x, local_y, 0);
        else if (GTK_IS_RANGE(target) &&
                 widget_local_point(toplevel, target, root_x - origin_x,
                                    root_y - origin_y, &local_x, &local_y)) {
            update_range(target, local_x);
            touch_debug("range-down", target, local_x,
                        (gint)(gtk_range_get_value(GTK_RANGE(target)) + 0.5));
        }
        return;
    }

    if (!touch->active || !touch->pressed_widget || !touch->pressed_toplevel)
        return;

    toplevel = touch->pressed_toplevel;
    target = touch->pressed_widget;
    if (!GTK_WIDGET_REALIZED(target) || !GTK_WIDGET_MAPPED(target)) {
        nes_gtk_touch_reset(touch);
        return;
    }
    gdk_window_get_origin(gtk_widget_get_window(toplevel), &origin_x, &origin_y);
    root_x = (gint)(((gint64)screen_x * root_width) / framebuffer_width);
    root_y = (gint)(((gint64)screen_y * root_height) / framebuffer_height);

    if (widget_local_point(toplevel, target, root_x - origin_x,
                           root_y - origin_y, &local_x, &local_y)) {
        if (GTK_IS_TREE_VIEW(target) && phase == NES_GTK_TOUCH_MOVE)
            send_tree_event(target, GDK_MOTION_NOTIFY, local_x, local_y,
                            GDK_BUTTON1_MASK);
        else if (GTK_IS_RANGE(target) &&
                 (phase == NES_GTK_TOUCH_MOVE || phase == NES_GTK_TOUCH_UP)) {
            update_range(target, local_x);
            if (phase == NES_GTK_TOUCH_MOVE)
                touch_debug("range-move", target, local_x,
                            (gint)(gtk_range_get_value(GTK_RANGE(target)) + 0.5));
        }
    }

    if (phase == NES_GTK_TOUCH_UP) {
        if (GTK_IS_TREE_VIEW(target)) {
            if (widget_local_point(toplevel, target, root_x - origin_x,
                                   root_y - origin_y, &local_x, &local_y))
                send_tree_event(target, GDK_BUTTON_RELEASE, local_x, local_y,
                                GDK_BUTTON1_MASK);
            touch_debug("tree-up", target, root_x - origin_x, root_y - origin_y);
        } else if (GTK_IS_RANGE(target)) {
            touch_debug("range-up", target, local_x,
                        (gint)(gtk_range_get_value(GTK_RANGE(target)) + 0.5));
        } else if (widget_contains_point(toplevel, target,
                                         root_x - origin_x, root_y - origin_y,
                                         &local_x, &local_y)) {
            if (GTK_IS_TOGGLE_BUTTON(target)) {
                gboolean active = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(target));
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(target), !active);
                touch_debug(active ? "toggle-off" : "toggle-on",
                            target, local_x, local_y);
            } else if (GTK_IS_BUTTON(target)) {
                gtk_button_clicked(GTK_BUTTON(target));
                touch_debug("button-click", target, local_x, local_y);
            }
        } else {
            touch_debug("up-outside-target", target,
                        root_x - origin_x, root_y - origin_y);
        }
        nes_gtk_touch_reset(touch);
        return;
    }

    touch->last_x = screen_x;
    touch->last_y = screen_y;
}
