/* What the files of the user interface share: plugin.c, popup.c and tooltip.c. */

#ifndef PLUGIN_H
#define PLUGIN_H

#include <gtk/gtk.h>
#include <xfconf/xfconf.h>
#include <libxfce4panel/libxfce4panel.h>

#include "monitor.h"
#include "night.h"

typedef struct {
  XfcePanelPlugin *panel;
  GdkScreen *screen;
  XfconfChannel *conf;   /* NULL: the settings are not saved */
  GtkWidget *button, *icon;
  GList *monitors;       /* Monitor, left to right */
  gboolean linked;       /* change all monitors together */
  Night night;
  guint tick_id, rescan_id;
  gulong screen_handler;

  /* popup.c */
  GtkWidget *window;     /* NULL until the first click */
  GtkWidget *monitor_box, *night_switch, *night_info, *warmth, *sched_check, *from, *to, *sched_row;
  GList *rows;           /* one per monitor: its slider */
  gboolean updating;     /* a slider is moved by us, not by the user */
  gboolean blocking, grabbed;   /* only for panels before 4.20: autohide is off, we get all clicks */

  /* tooltip.c */
  GtkTooltip *osd_tip;   /* owns osd, its window */
  GtkWidget *osd;
  guint osd_id;
  gboolean scrolled;     /* the pointer has scrolled on the icon and is still there */
} Plugin;

/* plugin.c */
void plugin_save_bool (Plugin *p, const gchar *key, gboolean value);
void plugin_save_int (Plugin *p, const gchar *key, gint value);

/* popup.c: the window with the sliders */
void popup_build (Plugin *p);
gboolean popup_visible (Plugin *p);
void popup_open (Plugin *p);
void popup_close (Plugin *p);
void popup_destroy (Plugin *p);
void popup_monitors_changed (Plugin *p);              /* p->monitors is another list now */
void popup_monitor_changed (Plugin *p, Monitor *m);   /* a value or an error of m changed */
void popup_night_changed (Plugin *p);

/* tooltip.c: what the icon says when the pointer is on it */
void tooltip_update (Plugin *p);
void osd_show (Plugin *p);     /* the level, while scrolling */
void osd_hide (Plugin *p);
void osd_destroy (Plugin *p);

#endif
