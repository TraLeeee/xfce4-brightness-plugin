/* Test the plugin without installing it: harness ./libbrightness.so OUTDIR
 * Events are sent inside the process, so the real pointer is never used. */
#include <math.h>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/extensions/Xrandr.h>
#include <gmodule.h>
#include <libxfce4panel/libxfce4panel.h>

typedef GtkWidget *(*Construct) (const gchar *, gint, const gchar *, const gchar *, gchar **, GdkScreen *);
static const gchar *out;
static gint failed;

static void
check (const gchar *what, gboolean ok)
{
  g_print ("%s  %s\n", ok ? "PASS" : "FAIL", what);
  failed += !ok;
}

static void
wait_ms (gint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;
  while (g_get_monotonic_time () < end)
    {
      while (gtk_events_pending ())
        gtk_main_iteration ();
      g_usleep (5000);
    }
}

static void
find (GtkWidget *w, gpointer data)
{
  gpointer *q = data;
  if (g_type_is_a (G_OBJECT_TYPE (w), GPOINTER_TO_SIZE (q[0])))
    q[1] = g_list_append (q[1], w);
  if (GTK_IS_CONTAINER (w))
    gtk_container_forall (GTK_CONTAINER (w), find, data);
}

static GList *
all (GtkWidget *root, GType type)
{
  gpointer q[2] = { GSIZE_TO_POINTER (type), NULL };
  find (root, q);
  return q[1];
}

static void
snapshot (GtkWidget *w, const gchar *name)
{
  gint width = gtk_widget_get_allocated_width (w), height = gtk_widget_get_allocated_height (w);
  cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create (s);
  g_autofree gchar *file = g_build_filename (out, name, NULL);
  gtk_widget_draw (w, cr);
  cairo_destroy (cr);
  cairo_surface_write_to_png (s, file);
  cairo_surface_destroy (s);
}

static gint
bus (gint n)
{
  g_autofree gchar *name = g_strdup_printf ("bus%d", n), *file = g_build_filename (out, name, NULL), *text = NULL;
  return g_file_get_contents (file, &text, NULL, NULL) ? atoi (text) : -1;
}

/* Blue channel at full white on the first active CRTC, 0..1. */
static gdouble
blue (void)
{
  Display *d = GDK_DISPLAY_XDISPLAY (gdk_display_get_default ());
  XRRScreenResources *r = XRRGetScreenResourcesCurrent (d, DefaultRootWindow (d));
  gdouble v = -1;
  for (gint i = 0; i < r->ncrtc && v < 0; i++)
    {
      XRRCrtcInfo *c = XRRGetCrtcInfo (d, r, r->crtcs[i]);
      if (c->mode != None)
        {
          XRRCrtcGamma *g = XRRGetCrtcGamma (d, r->crtcs[i]);
          v = g->blue[g->size - 1] / 65535.0;
          XRRFreeGamma (g);
        }
      XRRFreeCrtcInfo (c);
    }
  XRRFreeScreenResources (r);
  return v;
}

/* The night light gives back the colours that were there, whatever they were. */
static gboolean
restored (gdouble start)
{
  return fabs (blue () - start) < 0.002;
}

static void
click (GtkWidget *b)
{
  GdkEvent *e = gdk_event_new (GDK_BUTTON_PRESS);
  e->button.window = g_object_ref (gtk_widget_get_window (b));
  e->button.button = 1;
  gdk_event_set_device (e, gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_display_get_default ())));
  gtk_widget_event (b, e);
  gdk_event_free (e);
}

/* A mouse event on a slider, at a fraction of its width, through the normal GTK event path. */
static void
mouse (GtkWidget *scale, GdkEventType type, gdouble where)
{
  GdkEvent *e = gdk_event_new (type);
  GdkWindow *win = NULL;
  gpointer owner;
  gdouble x, y;
  gint ox, oy;

  for (GList *l = gdk_window_peek_children (gtk_widget_get_window (scale)); l != NULL; l = l->next)
    {
      gdk_window_get_user_data (l->data, &owner);
      if (owner == scale)
        win = l->data;
    }
  if (win == NULL)
    g_error ("the slider has no event window");
  x = gdk_window_get_width (win) * where;
  y = gdk_window_get_height (win) / 2.0;
  gdk_window_get_origin (win, &ox, &oy);
  e->any.window = g_object_ref (win);
  if (type == GDK_MOTION_NOTIFY)
    {
      e->motion.x = x;
      e->motion.y = y;
      e->motion.x_root = ox + x;
      e->motion.y_root = oy + y;
      e->motion.state = GDK_BUTTON1_MASK;
    }
  else
    {
      e->button.button = 1;
      e->button.x = x;
      e->button.y = y;
      e->button.x_root = ox + x;
      e->button.y_root = oy + y;
      e->button.state = type == GDK_BUTTON_RELEASE ? GDK_BUTTON1_MASK : 0;
    }
  gdk_event_set_device (e, gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_display_get_default ())));
  gtk_main_do_event (e);
  gdk_event_free (e);
}

static void
scroll (GtkWidget *b, GdkScrollDirection dir)
{
  GdkEvent *e = gdk_event_new (GDK_SCROLL);
  e->scroll.window = g_object_ref (gtk_widget_get_window (b));
  e->scroll.direction = dir;
  gtk_widget_event (b, e);
  gdk_event_free (e);
}

static void
leave (GtkWidget *b)
{
  GdkEvent *e = gdk_event_new (GDK_LEAVE_NOTIFY);
  e->crossing.window = g_object_ref (gtk_widget_get_window (b));
  gtk_widget_event (b, e);
  gdk_event_free (e);
}

/* The level shown while scrolling, or NULL while it is hidden. */
static GtkWidget *
osd (void)
{
  for (GList *l = gtk_window_list_toplevels (); l != NULL; l = l->next)
    if (g_strcmp0 (gtk_window_get_title (l->data), "Brightness level") == 0 && gtk_widget_get_visible (l->data))
      return l->data;
  return NULL;
}

static const gchar *
osd_text (void)
{
  return osd () != NULL ? gtk_label_get_text (all (osd (), GTK_TYPE_LABEL)->data) : NULL;
}

static GtkWidget *
popup (void)
{
  GList *l = gtk_window_list_toplevels ();
  for (; l != NULL; l = l->next)
    if (g_strcmp0 (gtk_window_get_title (l->data), "Brightness") == 0)
      return l->data;
  return NULL;
}

int
main (int argc, char **argv)
{
  Construct make;
  gtk_init (&argc, &argv);
  out = argv[2];
  GModule *mod = g_module_open (argv[1], G_MODULE_BIND_LOCAL);
  if (mod == NULL || !g_module_symbol (mod, "xfce_panel_module_construct", (gpointer *) &make))
    g_error ("%s", g_module_error ());

  GtkWidget *win = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  GtkWidget *plugin = make ("brightness", 9999, "Brightness", "", NULL, gdk_screen_get_default ());
  gtk_container_add (GTK_CONTAINER (win), plugin);
  gtk_widget_show (plugin);
  gtk_widget_show (win);
  wait_ms (1500);

  GtkWidget *b = all (plugin, GTK_TYPE_TOGGLE_BUTTON)->data;
  g_print ("tooltip:\n%s\n", gtk_widget_get_tooltip_text (b));
  click (b);
  wait_ms (1000);
  GtkWidget *p = popup ();
  check ("click opens the popup", p != NULL && gtk_widget_get_visible (p));
  GList *scales = all (p, GTK_TYPE_SCALE), *checks = all (p, GTK_TYPE_CHECK_BUTTON);
  GtkWidget *sw = all (p, GTK_TYPE_SWITCH)->data;
  check ("two monitor sliders and one warmth slider", g_list_length (scales) == 3);
  GtkRange *s1 = scales->data, *s2 = scales->next->data, *warmth = scales->next->next->data;
  check ("sliders show the read values 70 and 40", gtk_range_get_value (s1) == 70 && gtk_range_get_value (s2) == 40);
  GList *times = all (p, GTK_TYPE_SPIN_BUTTON);
  GtkAllocation a;
  PangoRectangle ink;
  gtk_widget_get_allocation (times->data, &a);
  pango_layout_get_pixel_extents (gtk_entry_get_layout (times->data), &ink, NULL);
  GdkRectangle area;
  gtk_entry_get_text_area (times->data, &area);
  g_print ("time '%s' '%s', widget %d px, text area %d px, text %d px\n", gtk_entry_get_text (times->data),
           gtk_entry_get_text (times->next->data), a.width, area.width, ink.width);
  check ("times read 18:00 and 06:00 and fit", !g_strcmp0 (gtk_entry_get_text (times->data), "18:00")
         && !g_strcmp0 (gtk_entry_get_text (times->next->data), "06:00") && area.width >= ink.width);
  snapshot (p, "popup-day.png");

  for (gint v = 69; v >= 25; v--)       /* a drag */
    {
      gtk_range_set_value (s1, v);
      wait_ms (10);
    }
  wait_ms (1200);
  check ("dragging slider 1 to 25 sets only monitor 1", bus (6) == 25 && bus (11) == 40);
  gtk_toggle_button_set_active (checks->data, TRUE);
  gtk_range_set_value (s2, 55);
  wait_ms (1000);
  check ("together: both monitors at 55", bus (6) == 55 && bus (11) == 55 && gtk_range_get_value (s1) == 55);

  scroll (b, GDK_SCROLL_UP);
  scroll (b, GDK_SCROLL_UP);
  scroll (b, GDK_SCROLL_DOWN);
  scroll (b, GDK_SCROLL_UP);
  wait_ms (1200);
  check ("scroll on the icon: +10", bus (6) == 65 && bus (11) == 65 && gtk_range_get_value (s2) == 65);

  gdouble before = blue ();
  gtk_toggle_button_set_active (checks->next->data, FALSE);   /* no schedule */
  gtk_switch_set_active (GTK_SWITCH (sw), TRUE);
  wait_ms (300);
  g_print ("blue: %.3f -> %.3f\n", before, blue ());
  check ("night light lowers blue", blue () < before * 0.85);
  snapshot (p, "popup-night.png");
  snapshot (plugin, "icon-night.png");
  gtk_switch_set_active (GTK_SWITCH (sw), FALSE);
  wait_ms (200);
  check ("switching off restores the colours", restored (before));
  mouse (GTK_WIDGET (warmth), GDK_BUTTON_PRESS, 0.5);
  mouse (GTK_WIDGET (warmth), GDK_MOTION_NOTIFY, 0.6);
  wait_ms (50);
  gdouble mid = blue ();
  mouse (GTK_WIDGET (warmth), GDK_MOTION_NOTIFY, 0.75);
  wait_ms (50);
  g_print ("drag: blue %.3f -> %.3f\n", mid, blue ());
  check ("dragging the warmth slider follows the pointer", mid < before * 0.9 && blue () < mid);
  mouse (GTK_WIDGET (warmth), GDK_BUTTON_RELEASE, 0.75);
  check ("letting go ends the preview at once", restored (before));
  wait_ms (200);
  check ("and it stays off", restored (before));

  mouse (GTK_WIDGET (warmth), GDK_BUTTON_PRESS, 0.7);
  wait_ms (200);
  check ("the preview is on again", blue () < before * 0.6);
  click (b);
  wait_ms (100);
  check ("a second click closes the popup", !gtk_widget_get_visible (p));
  check ("closing the popup during a drag ends the preview", restored (before));

  check ("no level before scrolling", osd () == NULL);
  scroll (b, GDK_SCROLL_UP);
  check ("scrolling shows the new level at once", !g_strcmp0 (osd_text (), "Monitor 1: 70%\nMonitor 2: 70%"));
  scroll (b, GDK_SCROLL_DOWN);
  scroll (b, GDK_SCROLL_DOWN);
  check ("the level follows every step", !g_strcmp0 (osd_text (), "Monitor 1: 60%\nMonitor 2: 60%"));
  wait_ms (1000);
  check ("the level is still right after the write", !g_strcmp0 (osd_text (), "Monitor 1: 60%\nMonitor 2: 60%") && bus (6) == 60 && bus (11) == 60);
  if (osd () != NULL)
    {
      gint bx, by, ox, oy;
      gdk_window_get_origin (gtk_widget_get_window (b), &bx, &by);
      gtk_window_get_position (GTK_WINDOW (osd ()), &ox, &oy);
      g_print ("icon at %d,%d, level at %d,%d\n", bx, by, ox, oy);
      snapshot (osd (), "level.png");
    }
  check ("no normal tooltip on top of the level", !gtk_widget_get_has_tooltip (b));
  wait_ms (1000);
  check ("the level hides by itself", osd () == NULL);
  scroll (b, GDK_SCROLL_UP);
  leave (b);
  check ("leaving the icon hides the level and restores the tooltip", osd () == NULL && gtk_widget_get_has_tooltip (b));
  wait_ms (1000);
  gtk_toggle_button_set_active (checks->data, FALSE);
  gtk_range_set_value (s1, 30);
  wait_ms (1000);
  scroll (b, GDK_SCROLL_UP);
  check ("different levels get one line each", !g_strcmp0 (osd_text (), "Monitor 1: 35%\nMonitor 2: 70%"));
  wait_ms (200);
  if (osd () != NULL)
    snapshot (osd (), "level-two.png");
  wait_ms (1000);
  gtk_switch_set_active (GTK_SWITCH (sw), TRUE);
  g_signal_emit_by_name (plugin, "free-data");
  check ("removing the plugin restores the colours", restored (before));
  g_print ("%d failed\n", failed);
  return failed != 0;
}
