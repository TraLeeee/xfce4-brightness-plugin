/* xfce4 panel plugin: monitor brightness (DDC/CI through ddcutil) and night light (gamma).
 *
 * This file is the icon on the panel and what holds the rest together:
 *   monitor.c    brightness of each monitor         connector.c, edid.c   finding its I2C bus
 *   night.c      colour temperature and schedule    display-x11.c         outputs and gamma
 *   popup.c      the window with the sliders        tooltip.c             texts next to the icon */

#include <glib/gi18n-lib.h>

#include "connector.h"
#include "display.h"
#include "plugin.h"

#define SCROLL_STEP 5

/* ---------- settings ---------- */

void
plugin_save_bool (Plugin *p, const gchar *key, gboolean value)
{
  if (p->conf != NULL)
    xfconf_channel_set_bool (p->conf, key, value);
}

void
plugin_save_int (Plugin *p, const gchar *key, gint value)
{
  if (p->conf != NULL)
    xfconf_channel_set_int (p->conf, key, value);
}

static void
settings_load (Plugin *p)
{
  Night *n = &p->night;

  if (!xfconf_init (NULL))
    return;
  p->conf = xfconf_channel_new_with_property_base ("xfce4-panel", xfce_panel_plugin_get_property_base (p->panel));
  p->linked = xfconf_channel_get_bool (p->conf, "/linked", p->linked);
  n->on = xfconf_channel_get_bool (p->conf, "/night-light", n->on);
  n->sched = xfconf_channel_get_bool (p->conf, "/schedule", n->sched);
  n->temp = CLAMP (xfconf_channel_get_int (p->conf, "/temperature", n->temp), NIGHT_MIN_K, NIGHT_MAX_K);
  n->from_min = CLAMP (xfconf_channel_get_int (p->conf, "/from", n->from_min), 0, 1439);
  n->to_min = CLAMP (xfconf_channel_get_int (p->conf, "/to", n->to_min), 0, 1439);
}

/* ---------- night light ---------- */

/* Not every icon theme has every icon: the first name that it has is used. */
static void
icon_set (Plugin *p, gboolean night)
{
  static const gchar *day_names[] = { "display-brightness-symbolic", "display-brightness",
                                      "video-display-symbolic", "video-display", NULL };
  static const gchar *night_names[] = { "night-light-symbolic", "weather-clear-night-symbolic",
                                        "display-brightness-symbolic", "video-display", NULL };
  g_autoptr (GIcon) icon = g_themed_icon_new_from_names ((gchar **) (night ? night_names : day_names), -1);

  gtk_image_set_from_gicon (GTK_IMAGE (p->icon), icon, GTK_ICON_SIZE_MENU);
}

static void
night_changed (gpointer data)
{
  Plugin *p = data;

  icon_set (p, p->night.target_k != NIGHT_NEUTRAL_K);
  popup_night_changed (p);
  tooltip_update (p);
}

/* The schedule has no timer of its own: look at the clock now and then. */
static gboolean
tick (gpointer data)
{
  Plugin *p = data;
  night_apply (&p->night, TRUE);
  return G_SOURCE_CONTINUE;
}

/* ---------- monitors ---------- */

static void
monitor_changed (Monitor *m, gpointer data)
{
  Plugin *p = data;

  popup_monitor_changed (p, m);
  tooltip_update (p);
}

static void
monitors_read (Plugin *p)
{
  g_list_foreach (p->monitors, (GFunc) monitor_read, NULL);
}

static gboolean
rescan (gpointer data)
{
  Plugin *p = data;
  GList *outputs = display_outputs (p->screen);

  p->rescan_id = 0;
  p->monitors = monitors_update (p->monitors, outputs, CONNECTOR_SYSFS, monitor_changed, p);
  display_outputs_free (outputs);
  popup_monitors_changed (p);
  monitors_read (p);
  night_apply (&p->night, FALSE);
  return G_SOURCE_REMOVE;
}

static void
screen_changed (GdkScreen *screen, Plugin *p)
{
  /* A monitor that wakes up needs a moment before it answers. */
  if (p->rescan_id != 0)
    g_source_remove (p->rescan_id);
  p->rescan_id = g_timeout_add (2000, rescan, p);
}

/* ---------- panel button ---------- */

static gboolean
button_pressed (GtkWidget *w, GdkEventButton *event, Plugin *p)
{
  if (event->button != 1 || event->type != GDK_BUTTON_PRESS || (event->state & GDK_CONTROL_MASK))
    return FALSE;
  osd_hide (p);
  if (popup_visible (p))
    popup_close (p);
  else
    {
      monitors_read (p);      /* the monitor's own buttons may have changed it */
      popup_open (p);
    }
  return TRUE;
}

static gboolean
button_scrolled (GtkWidget *w, GdkEventScroll *event, Plugin *p)
{
  gint step = event->direction == GDK_SCROLL_UP ? SCROLL_STEP
            : event->direction == GDK_SCROLL_DOWN ? -SCROLL_STEP : 0;

  if (step == 0)
    return FALSE;
  for (GList *l = p->monitors; l != NULL; l = l->next)
    {
      Monitor *m = l->data;
      if (m->value >= 0)
        monitor_set (m, monitor_level (m) + step);
      else
        monitor_read (m);
    }
  /* The popup has its own numbers, in the same place. */
  if (p->monitors != NULL && !popup_visible (p))
    {
      p->scrolled = TRUE;
      gtk_widget_set_has_tooltip (p->button, FALSE);
      osd_show (p);
    }
  return TRUE;
}

static gboolean
button_left (GtkWidget *w, GdkEventCrossing *event, Plugin *p)
{
  if (p->scrolled)
    {
      osd_hide (p);
      p->scrolled = FALSE;
      tooltip_update (p);
    }
  return FALSE;
}

static gboolean
size_changed (XfcePanelPlugin *panel, gint size, Plugin *p)
{
  size /= xfce_panel_plugin_get_nrows (panel);
  gtk_widget_set_size_request (p->button, size, size);
  gtk_image_set_pixel_size (GTK_IMAGE (p->icon), xfce_panel_plugin_get_icon_size (panel));
  return TRUE;
}

/* ---------- start and end ---------- */

static void
plugin_free (XfcePanelPlugin *panel, Plugin *p)
{
  g_signal_handler_disconnect (p->screen, p->screen_handler);
  g_source_remove (p->tick_id);
  if (p->rescan_id != 0)
    g_source_remove (p->rescan_id);
  osd_destroy (p);
  night_stop (&p->night);
  popup_destroy (p);        /* before the monitors: its sliders point at them */
  monitors_free (p->monitors);
  if (p->conf != NULL)
    {
      g_object_unref (p->conf);
      xfconf_shutdown ();
    }
  g_free (p);
}

static void
plugin_construct (XfcePanelPlugin *panel)
{
  Plugin *p;

  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");

  /* A remote session has no real monitor, and must not change those of the local seat. */
  if (g_getenv ("XRDP_SESSION") != NULL || !display_supported (gdk_display_get_default ()))
    {
      gtk_widget_hide (GTK_WIDGET (panel));
      return;
    }

  p = g_new0 (Plugin, 1);
  p->panel = panel;
  p->screen = gtk_widget_get_screen (GTK_WIDGET (panel));
  night_init (&p->night, p->screen, night_changed, p);
  settings_load (p);

  p->button = xfce_panel_create_toggle_button ();
  p->icon = gtk_image_new ();
  gtk_container_add (GTK_CONTAINER (p->button), p->icon);
  gtk_container_add (GTK_CONTAINER (panel), p->button);
  gtk_widget_add_events (p->button, GDK_SCROLL_MASK);
  xfce_panel_plugin_add_action_widget (panel, p->button);
  xfce_panel_plugin_set_small (panel, TRUE);
  gtk_widget_show_all (p->button);

  g_signal_connect (p->button, "button-press-event", G_CALLBACK (button_pressed), p);
  g_signal_connect (p->button, "scroll-event", G_CALLBACK (button_scrolled), p);
  g_signal_connect (p->button, "leave-notify-event", G_CALLBACK (button_left), p);
  g_signal_connect (panel, "size-changed", G_CALLBACK (size_changed), p);
  g_signal_connect (panel, "free-data", G_CALLBACK (plugin_free), p);
  p->screen_handler = g_signal_connect (p->screen, "monitors-changed", G_CALLBACK (screen_changed), p);
  p->tick_id = g_timeout_add_seconds (30, tick, p);
  rescan (p);
}

XFCE_PANEL_PLUGIN_REGISTER (plugin_construct)
