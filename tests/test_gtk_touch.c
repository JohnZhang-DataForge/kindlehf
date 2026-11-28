#include "gtk_touch.h"

#include <gtk/gtk.h>
#include <stdio.h>

static int button_clicks;
static int tree_releases;
static int nested_toggle_changes;
static int nested_range_changes;

static void on_button_clicked(GtkButton *button, gpointer data) {
    (void)button;
    (void)data;
    button_clicks++;
}

static void on_nested_toggle(GtkToggleButton *button, gpointer data) {
    (void)button;
    (void)data;
    nested_toggle_changes++;
}

static void on_nested_range(GtkRange *range, gpointer data) {
    (void)range;
    (void)data;
    nested_range_changes++;
}

static gboolean on_tree_release(GtkWidget *widget, GdkEventButton *event,
                                gpointer data) {
    (void)widget;
    (void)event;
    (void)data;
    tree_releases++;
    return TRUE;
}

static void feed_widget(NesGtkTouch *touch, GtkWidget *widget, int phase,
                        double fx, double fy, int screen_w, int screen_h) {
    GtkAllocation allocation;
    GtkWidget *toplevel = gtk_widget_get_toplevel(widget);
    GdkWindow *window = gtk_widget_get_window(toplevel);
    gint origin_x = 0, origin_y = 0, root_x = 0, root_y = 0;

    gtk_widget_get_allocation(widget, &allocation);
    if (!window || !gtk_widget_translate_coordinates(
            widget, toplevel,
            (gint)(allocation.width * fx),
            (gint)(allocation.height * fy),
            &root_x, &root_y)) {
        fprintf(stderr, "could not calculate widget test coordinates\n");
        return;
    }
    gdk_window_get_origin(window, &origin_x, &origin_y);
    nes_gtk_touch_feed(touch, phase, origin_x + root_x, origin_y + root_y,
                       screen_w, screen_h);
}

int main(int argc, char **argv) {
    GtkWidget *window, *box, *button, *toggle, *scale, *tree;
    GtkWidget *scrolled, *settings_box, *nested_toggle, *nested_scale;
    GtkListStore *store;
    GtkTreeIter iter;
    NesGtkTouch touch;
    GdkScreen *screen;
    int screen_w, screen_h;
    int failures = 0;

    gtk_init(&argc, &argv);
    screen = gdk_screen_get_default();
    screen_w = gdk_screen_get_width(screen);
    screen_h = gdk_screen_get_height(screen);
    nes_gtk_touch_init(&touch);

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(window), 480, 360);
    box = gtk_vbox_new(FALSE, 8);
    button = gtk_button_new_with_label("Open Game");
    toggle = gtk_toggle_button_new_with_label("Options");
    scale = gtk_hscale_new_with_range(0, 100, 1);
    store = gtk_list_store_new(1, G_TYPE_STRING);
    gtk_list_store_append(store, &iter);
    gtk_list_store_set(store, &iter, 0, "test row", -1);
    tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    scrolled = gtk_scrolled_window_new(NULL, NULL);
    settings_box = gtk_vbox_new(FALSE, 8);
    nested_toggle = gtk_check_button_new_with_label("Dark launcher theme");
    nested_scale = gtk_hscale_new_with_range(0, 100, 1);
    gtk_box_pack_start(GTK_BOX(settings_box), nested_toggle, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(settings_box), nested_scale, FALSE, FALSE, 4);
    gtk_scrolled_window_add_with_viewport(GTK_SCROLLED_WINDOW(scrolled),
                                          settings_box);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), toggle, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), scale, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), scrolled, TRUE, TRUE, 4);
    gtk_box_pack_start(GTK_BOX(box), tree, TRUE, TRUE, 4);
    gtk_container_add(GTK_CONTAINER(window), box);
    g_signal_connect(button, "clicked", G_CALLBACK(on_button_clicked), NULL);
    g_signal_connect(nested_toggle, "toggled",
                     G_CALLBACK(on_nested_toggle), NULL);
    g_signal_connect(nested_scale, "value-changed",
                     G_CALLBACK(on_nested_range), NULL);
    g_signal_connect(tree, "button-release-event",
                     G_CALLBACK(on_tree_release), NULL);
    gtk_widget_show_all(window);
    while (gtk_events_pending()) gtk_main_iteration();

    feed_widget(&touch, button, NES_GTK_TOUCH_DOWN, 0.5, 0.5, screen_w, screen_h);
    feed_widget(&touch, button, NES_GTK_TOUCH_UP, 0.5, 0.5, screen_w, screen_h);
    if (button_clicks != 1) {
        fprintf(stderr, "button touch dispatch failed: clicks=%d\n", button_clicks);
        failures++;
    }

    feed_widget(&touch, toggle, NES_GTK_TOUCH_DOWN, 0.5, 0.5, screen_w, screen_h);
    feed_widget(&touch, toggle, NES_GTK_TOUCH_UP, 0.5, 0.5, screen_w, screen_h);
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle))) {
        fprintf(stderr, "toggle touch dispatch failed\n");
        failures++;
    }

    feed_widget(&touch, scale, NES_GTK_TOUCH_DOWN, 0.8, 0.5, screen_w, screen_h);
    feed_widget(&touch, scale, NES_GTK_TOUCH_UP, 0.8, 0.5, screen_w, screen_h);
    if (gtk_range_get_value(GTK_RANGE(scale)) < 60.0) {
        fprintf(stderr, "range touch dispatch failed: value=%g\n",
                gtk_range_get_value(GTK_RANGE(scale)));
        failures++;
    }

    feed_widget(&touch, tree, NES_GTK_TOUCH_DOWN, 0.5, 0.5, screen_w, screen_h);
    feed_widget(&touch, tree, NES_GTK_TOUCH_UP, 0.5, 0.5, screen_w, screen_h);
    if (tree_releases != 1) {
        fprintf(stderr, "tree-view touch dispatch failed: releases=%d\n",
                tree_releases);
        failures++;
    }

    feed_widget(&touch, nested_toggle, NES_GTK_TOUCH_DOWN,
                0.5, 0.5, screen_w, screen_h);
    feed_widget(&touch, nested_toggle, NES_GTK_TOUCH_UP,
                0.5, 0.5, screen_w, screen_h);
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(nested_toggle)) ||
        nested_toggle_changes != 1) {
        fprintf(stderr, "nested viewport toggle failed: active=%d changes=%d\n",
                gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(nested_toggle)),
                nested_toggle_changes);
        failures++;
    }

    feed_widget(&touch, nested_scale, NES_GTK_TOUCH_DOWN,
                0.85, 0.5, screen_w, screen_h);
    feed_widget(&touch, nested_scale, NES_GTK_TOUCH_UP,
                0.85, 0.5, screen_w, screen_h);
    if (gtk_range_get_value(GTK_RANGE(nested_scale)) < 65.0 ||
        nested_range_changes == 0) {
        fprintf(stderr, "nested viewport range failed: value=%g changes=%d\n",
                gtk_range_get_value(GTK_RANGE(nested_scale)),
                nested_range_changes);
        failures++;
    }

    nes_gtk_touch_reset(&touch);
    gtk_widget_destroy(window);
    g_object_unref(store);
    if (failures) return 1;
    puts("GTK2 evdev touch bridge smoke test: PASS");
    return 0;
}
