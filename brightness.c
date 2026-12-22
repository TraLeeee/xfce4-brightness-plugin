/* xfce4 panel plugin: monitor brightness (DDC/CI through ddcutil) and night light (XRandR gamma).
 *
 * Brightness: `ddcutil --bus N getvcp/setvcp 10`, always asynchronous, one command per monitor
 * at a time. While a command runs, only the newest wanted value is kept.
 * Night light: gamma ramp on every active CRTC, so it needs X11 and no extra program. */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/extensions/Xrandr.h>
#include <xfconf/xfconf.h>
#include <libxfce4panel/libxfce4panel.h>

#define NEUTRAL_K 6500
#define MIN_K 2500
#define MAX_K 6000
#define RAMP_MIN 30      /* fade length at both ends of the schedule, in minutes */
#define SCROLL_STEP 5
#define OSD_MS 1500      /* how long the level stays visible after the last scroll step */

typedef struct _Plugin Plugin;

typedef struct {
  gint refs;
  Plugin *p;             /* NULL once the monitor was removed */
  gchar *connector;      /* XRandR name, e.g. HDMI-1 */
  gchar *model;
  gint x, bus;           /* bus -1: no I2C bus found */
  gint value, max;       /* value -1: unknown */
  gint target;           /* wanted percentage, -1: none */
  gint sent;             /* percentage being written, -1: reading */
  gboolean busy;
  gchar *error;
  GtkWidget *scale, *status;
} Monitor;

struct _Plugin {
  XfcePanelPlugin *panel;
  XfconfChannel *conf;
  GtkWidget *button, *icon, *window, *monitor_box;
  GtkTooltip *osd_tip;   /* owns osd, its window */
  GtkWidget *osd;
  GtkWidget *night_switch, *night_info, *warmth, *sched_check, *from, *to, *sched_row;
  GList *monitors;
  GCancellable *cancel;
  gboolean linked, night, sched;
  gint temp, from_min, to_min;
  gint applied_k;        /* last gamma temperature set by us */
  gboolean preview;      /* the warmth slider is held: show its colour */
  gboolean updating;
  gboolean scrolled;     /* the pointer has scrolled on the icon and is still there */
  guint tick_id, rescan_id, osd_id;
  gulong screen_handler;
  GdkScreen *screen;
};

static void monitor_run (Monitor *m);
static void night_apply (Plugin *p, gboolean force);

/* ---------- monitors ---------- */

static Monitor *monitor_ref (Monitor *m) { m->refs++; return m; }

static void
monitor_unref (Monitor *m)
{
  if (--m->refs > 0)
    return;
  g_free (m->connector);
  g_free (m->model);
  g_free (m->error);
  g_free (m);
}

static void
monitor_drop (gpointer data)
{
  Monitor *m = data;
  m->p = NULL;
  m->scale = m->status = NULL;
  monitor_unref (m);
}

/* "i2c-6" or "../../../i2c-6" -> 6 */
static gint
bus_number (const gchar *path)
{
  g_autofree gchar *base = g_path_get_basename (path);
  return g_str_has_prefix (base, "i2c-") ? atoi (base + 4) : -1;
}

static gchar *
edid_model (const gchar *sysdir)
{
  g_autofree gchar *file = g_build_filename (sysdir, "edid", NULL);
  g_autofree gchar *raw = NULL;
  gsize len = 0;

  if (!g_file_get_contents (file, &raw, &len, NULL) || len < 128)
    return NULL;
  for (gint off = 54; off <= 108; off += 18)
    {
      const guchar *d = (const guchar *) raw + off;
      if (d[0] == 0 && d[1] == 0 && d[3] == 0xfc)
        {
          gchar *s = g_strndup ((const gchar *) d + 5, 13);
          gchar *nl = strchr (s, '\n');
          if (nl != NULL)
            *nl = '\0';
          g_strstrip (s);
          if (*s != '\0' && g_utf8_validate (s, -1, NULL))
            return s;
          g_free (s);
        }
    }
  return NULL;
}

/* Property of an XRandR output with at least n items, or NULL. Free it with XFree(). */
static guchar *
output_property (Display *dpy, RROutput output, const gchar *name, gint format, gulong n)
{
  Atom atom = XInternAtom (dpy, name, True), type;
  guchar *data = NULL;
  gulong items = 0, rest;
  gint fmt = 0;

  if (atom == None || XRRGetOutputProperty (dpy, output, atom, 0, 32, False, False, AnyPropertyType,
                                            &type, &fmt, &items, &rest, &data) != Success)
    return NULL;
  if (fmt == format && items >= n)
    return data;
  if (data != NULL)
    XFree (data);
  return NULL;
}

/* An id is unique only within one graphics card, so compare the EDID too. */
static gboolean
connector_has_id (const gchar *path, glong id, const guchar *edid)
{
  g_autofree gchar *id_file = g_build_filename (path, "connector_id", NULL);
  g_autofree gchar *edid_file = g_build_filename (path, "edid", NULL);
  g_autofree gchar *text = NULL, *raw = NULL;
  gsize len = 0;

  if (!g_file_get_contents (id_file, &text, NULL, NULL) || atol (text) != id)
    return FALSE;
  return edid == NULL || (g_file_get_contents (edid_file, &raw, &len, NULL)
                          && len >= 128 && memcmp (raw, edid, 128) == 0);
}

static gchar *
without_dashes (const gchar *s)
{
  g_auto (GStrv) parts = g_strsplit (s, "-", -1);
  return g_strjoinv (NULL, parts);
}

/* The kernel says HDMI-A-1. Xorg says HDMI-1, or HDMI1 with the old Intel driver. */
static gboolean
connector_has_name (const gchar *kernel, const gchar *xorg)
{
  g_autofree gchar *a = NULL, *b = without_dashes (xorg);
  if (g_str_has_prefix (kernel, "HDMI-A-"))
    a = g_strconcat ("HDMI", kernel + 7, NULL);
  else
    a = without_dashes (kernel);
  return strcmp (a, b) == 0;
}

/* Find the kernel connector for an XRandR output, to get its I2C bus and name.
 * First by id: the AMD drivers count from 0 and say DisplayPort-0 for DP-1. Then by name. */
static void
monitor_lookup (Monitor *m, Display *dpy, RROutput output)
{
  const gchar *root = "/sys/class/drm";
  GDir *dir = g_dir_open (root, 0, NULL);
  const gchar *entry;
  guchar *id, *edid;

  m->bus = -1;
  if (dir == NULL)
    return;
  id = output_property (dpy, output, "CONNECTOR_ID", 32, 1);
  edid = output_property (dpy, output, "EDID", 8, 128);
  for (gint by_id = id != NULL; by_id >= 0 && m->bus < 0; by_id--)
    {
      g_dir_rewind (dir);
      while (m->bus < 0 && (entry = g_dir_read_name (dir)) != NULL)
        {
          const gchar *dash = strchr (entry, '-');
          g_autofree gchar *path = g_build_filename (root, entry, NULL);
          if (!g_str_has_prefix (entry, "card") || dash == NULL)
            continue;
          if (by_id ? !connector_has_id (path, *(glong *) id, edid) : !connector_has_name (dash + 1, m->connector))
            continue;

          g_autofree gchar *ddc = g_build_filename (path, "ddc", NULL);
          g_autofree gchar *link = g_file_read_link (ddc, NULL);
          if (link != NULL)
            m->bus = bus_number (link);
          g_free (m->model);
          m->model = edid_model (path);
        }
    }
  if (id != NULL)
    XFree (id);
  if (edid != NULL)
    XFree (edid);
  g_dir_close (dir);
}

static gint
monitor_cmp (gconstpointer a, gconstpointer b)
{
  return ((const Monitor *) a)->x - ((const Monitor *) b)->x;
}

static GList *
monitors_scan (Plugin *p)
{
  Display *dpy = GDK_SCREEN_XDISPLAY (p->screen);
  Window root = GDK_WINDOW_XID (gdk_screen_get_root_window (p->screen));
  XRRScreenResources *res;
  GList *list = NULL;

  gdk_x11_display_error_trap_push (gdk_screen_get_display (p->screen));
  res = XRRGetScreenResourcesCurrent (dpy, root);
  for (gint i = 0; res != NULL && i < res->noutput; i++)
    {
      XRROutputInfo *out = XRRGetOutputInfo (dpy, res, res->outputs[i]);
      if (out == NULL)
        continue;
      if (out->connection == RR_Connected && out->crtc != None)
        {
          XRRCrtcInfo *crtc = XRRGetCrtcInfo (dpy, res, out->crtc);
          Monitor *m = g_new0 (Monitor, 1);
          m->refs = 1;
          m->p = p;
          m->connector = g_strndup (out->name, out->nameLen);
          m->x = crtc != NULL ? crtc->x : 0;
          m->value = m->target = m->sent = -1;
          m->max = 100;
          if (crtc != NULL)
            XRRFreeCrtcInfo (crtc);
          monitor_lookup (m, dpy, res->outputs[i]);
          list = g_list_insert_sorted (list, m, monitor_cmp);
        }
      XRRFreeOutputInfo (out);
    }
  if (res != NULL)
    XRRFreeScreenResources (res);
  gdk_x11_display_error_trap_pop_ignored (gdk_screen_get_display (p->screen));
  return list;
}

/* The percentage to show: the wanted one while it is still being written. -1: unknown. */
static gint
monitor_level (const Monitor *m)
{
  return m->target >= 0 ? m->target : m->value;
}

/* One line per monitor. The name is left out only if there is a single monitor. */
static void
osd_update (Plugin *p)
{
  GString *s = g_string_new (NULL);
  gint n = 1;

  for (GList *l = p->monitors; l != NULL; l = l->next, n++)
    {
      gint level = monitor_level (l->data);
      if (p->monitors->next != NULL)
        g_string_append_printf (s, "%sMonitor %d: ", n > 1 ? "\n" : "", n);
      if (level >= 0)
        g_string_append_printf (s, "%d%%", level);
      else
        g_string_append (s, "unknown");
    }
  gtk_tooltip_set_text (p->osd_tip, s->str);
  g_string_free (s, TRUE);
}

static void
tooltip_update (Plugin *p)
{
  GString *s;
  gint n = 1;

  if (p->osd != NULL && gtk_widget_get_visible (p->osd))
    osd_update (p);
  /* Setting the text can make GTK show the tooltip, right on top of the level. */
  if (p->scrolled)
    return;
  s = g_string_new (NULL);
  for (GList *l = p->monitors; l != NULL; l = l->next, n++)
    {
      Monitor *m = l->data;
      if (m->value >= 0)
        g_string_append_printf (s, "Monitor %d: %d%%\n", n, m->value);
      else
        g_string_append_printf (s, "Monitor %d: unknown\n", n);
    }
  if (p->applied_k != NEUTRAL_K)
    g_string_append_printf (s, "Night light: %d K", p->applied_k);
  else
    g_string_append (s, p->night ? "Night light: waiting" : "Night light: off");
  gtk_widget_set_tooltip_text (p->button, s->str);
  g_string_free (s, TRUE);
}

static void
monitor_show (Monitor *m)
{
  if (m->p == NULL)
    return;
  if (m->scale != NULL)
    {
      /* Do not move the slider under the pointer while a newer value waits. */
      if (m->value >= 0 && m->target < 0)
        {
          m->p->updating = TRUE;
          gtk_range_set_value (GTK_RANGE (m->scale), m->value);
          m->p->updating = FALSE;
        }
      gtk_widget_set_sensitive (m->scale, m->value >= 0);
      gtk_label_set_text (GTK_LABEL (m->status),
                          m->error != NULL ? m->error : m->value < 0 ? "Reading…" : "");
      gtk_widget_set_visible (m->status, m->error != NULL || m->value < 0);
    }
  tooltip_update (m->p);
}

static void
monitor_fail (Monitor *m, const gchar *text)
{
  g_free (m->error);
  m->error = g_strdup (text);
}

static void
monitor_done (GObject *source, GAsyncResult *result, gpointer data)
{
  Monitor *m = data;
  g_autofree gchar *out = NULL;
  gboolean ok = g_subprocess_communicate_utf8_finish (G_SUBPROCESS (source), result, &out, NULL, NULL)
                && g_subprocess_get_successful (G_SUBPROCESS (source));
  gint cur, max;

  m->busy = FALSE;
  if (m->p == NULL)
    {
      monitor_unref (m);
      return;
    }

  if (m->sent >= 0)
    {
      if (ok)
        m->value = m->sent;
    }
  else
    {
      ok = ok && out != NULL && sscanf (out, "VCP 10 C %d %d", &cur, &max) == 2 && max > 0;
      if (ok)
        {
          m->max = max;
          m->value = CLAMP ((gint) lround (cur * 100.0 / max), 0, 100);
        }
    }

  if (ok)
    g_clear_pointer (&m->error, g_free);
  else
    monitor_fail (m, "No answer. Is the monitor on, with DDC/CI enabled in its menu?");

  if (m->target == m->sent || !ok)
    m->target = -1;
  m->sent = -1;
  if (m->target >= 0)
    monitor_run (m);
  monitor_show (m);
  monitor_unref (m);
}

/* Write m->target if there is one, otherwise read the current value. */
static void
monitor_run (Monitor *m)
{
  const gchar *tool = g_getenv ("BRIGHTNESS_DDCUTIL");   /* for tests */
  g_autofree gchar *dev = g_strdup_printf ("/dev/i2c-%d", m->bus);
  g_autofree gchar *bus = g_strdup_printf ("%d", m->bus);
  g_autofree gchar *val = NULL;
  g_autoptr (GSubprocess) proc = NULL;

  if (m->busy)
    return;
  if (m->bus < 0)
    monitor_fail (m, "This output has no DDC/CI bus.");
  else if (tool == NULL && access (dev, F_OK) != 0)
    monitor_fail (m, "The i2c-dev kernel module is not loaded.");
  else if (tool == NULL && access (dev, R_OK | W_OK) != 0)
    {
      g_autofree gchar *msg = g_strdup_printf ("No permission for %s. Log out and in again.", dev);
      monitor_fail (m, msg);
    }
  else
    {
      if (tool == NULL)
        tool = "ddcutil";
      m->sent = m->target;
      if (m->target >= 0)
        {
          val = g_strdup_printf ("%ld", lround (m->target * m->max / 100.0));
          proc = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
                                   tool, "--bus", bus, "--noverify", "setvcp", "10", val, NULL);
        }
      else
        proc = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
                                 tool, "--bus", bus, "--terse", "getvcp", "10", NULL);
      if (proc != NULL)
        {
          m->busy = TRUE;
          g_subprocess_communicate_utf8_async (proc, NULL, m->p->cancel, monitor_done, monitor_ref (m));
          return;
        }
      monitor_fail (m, "Cannot run ddcutil. Is it installed?");
    }
  m->target = m->sent = -1;
  monitor_show (m);
}

static void
monitor_set (Monitor *m, gint percent)
{
  m->target = CLAMP (percent, 0, 100);
  if (!m->busy)
    monitor_run (m);
}

static void
monitors_read (Plugin *p)
{
  for (GList *l = p->monitors; l != NULL; l = l->next)
    monitor_run (l->data);
}

static void
scale_changed (GtkRange *range, Monitor *m)
{
  Plugin *p = m->p;
  gint v = (gint) lround (gtk_range_get_value (range));

  if (p == NULL || p->updating)
    return;
  monitor_set (m, v);
  if (!p->linked)
    return;
  for (GList *l = p->monitors; l != NULL; l = l->next)
    {
      Monitor *o = l->data;
      if (o == m || o->value < 0)
        continue;
      p->updating = TRUE;
      gtk_range_set_value (GTK_RANGE (o->scale), v);
      p->updating = FALSE;
      monitor_set (o, v);
    }
}

static gchar *
percent_format (GtkScale *scale, gdouble v, gpointer data)
{
  return g_strdup_printf ("%d%%", (gint) lround (v));
}

static GtkWidget *
label_new (const gchar *text, const gchar *css_class)
{
  GtkWidget *w = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (w), 0);
  if (css_class != NULL)
    gtk_style_context_add_class (gtk_widget_get_style_context (w), css_class);
  return w;
}

static void
linked_toggled (GtkToggleButton *b, Plugin *p)
{
  p->linked = gtk_toggle_button_get_active (b);
  if (p->conf != NULL)
    xfconf_channel_set_bool (p->conf, "/linked", p->linked);
}

/* Fill the popup with one slider per monitor. */
static void
monitors_build (Plugin *p)
{
  gint n = 1;

  if (p->monitor_box == NULL)
    return;
  gtk_container_foreach (GTK_CONTAINER (p->monitor_box), (GtkCallback) gtk_widget_destroy, NULL);
  if (p->monitors == NULL)
    gtk_container_add (GTK_CONTAINER (p->monitor_box), label_new ("No monitor found.", "dim-label"));

  for (GList *l = p->monitors; l != NULL; l = l->next, n++)
    {
      Monitor *m = l->data;
      g_autofree gchar *title = g_strdup_printf ("Monitor %d  ·  %s", n, m->model != NULL ? m->model : m->connector);
      GtkWidget *name = label_new (title, NULL);

      gtk_widget_set_tooltip_text (name, m->connector);
      m->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
      gtk_scale_set_value_pos (GTK_SCALE (m->scale), GTK_POS_RIGHT);
      gtk_range_set_round_digits (GTK_RANGE (m->scale), 0);
      g_signal_connect (m->scale, "format-value", G_CALLBACK (percent_format), NULL);
      g_signal_connect (m->scale, "value-changed", G_CALLBACK (scale_changed), m);
      m->status = label_new ("", "dim-label");
      gtk_label_set_line_wrap (GTK_LABEL (m->status), TRUE);
      gtk_label_set_max_width_chars (GTK_LABEL (m->status), 34);

      gtk_container_add (GTK_CONTAINER (p->monitor_box), name);
      gtk_container_add (GTK_CONTAINER (p->monitor_box), m->scale);
      gtk_container_add (GTK_CONTAINER (p->monitor_box), m->status);
    }

  if (n > 2)
    {
      GtkWidget *link = gtk_check_button_new_with_label ("Change all monitors together");
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (link), p->linked);
      g_signal_connect (link, "toggled", G_CALLBACK (linked_toggled), p);
      gtk_container_add (GTK_CONTAINER (p->monitor_box), link);
    }
  gtk_widget_show_all (p->monitor_box);
  for (GList *l = p->monitors; l != NULL; l = l->next)
    monitor_show (l->data);
}

static gboolean
rescan (gpointer data)
{
  Plugin *p = data;
  GList *fresh = monitors_scan (p);

  p->rescan_id = 0;
  /* Keep known values, so the sliders do not go blank after a wake-up. */
  for (GList *l = fresh; l != NULL; l = l->next)
    for (GList *o = p->monitors; o != NULL; o = o->next)
      {
        Monitor *a = l->data, *b = o->data;
        if (strcmp (a->connector, b->connector) == 0)
          {
            a->value = b->value;
            a->max = b->max;
          }
      }
  /* Widgets first: their signals point at the old monitors. */
  if (p->monitor_box != NULL)
    gtk_container_foreach (GTK_CONTAINER (p->monitor_box), (GtkCallback) gtk_widget_destroy, NULL);
  g_list_free_full (p->monitors, monitor_drop);
  p->monitors = fresh;
  monitors_build (p);
  monitors_read (p);
  night_apply (p, TRUE);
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

/* ---------- night light ---------- */

/* Blackbody colour, Tanner Helland's approximation, 0..1 per channel. */
static void
kelvin_rgb (gdouble k, gdouble rgb[3])
{
  gdouble t = k / 100.0;
  rgb[0] = t <= 66 ? 255 : 329.698727446 * pow (t - 60, -0.1332047592);
  rgb[1] = t <= 66 ? 99.4708025861 * log (t) - 161.1195681661 : 288.1221695283 * pow (t - 60, -0.0755148492);
  rgb[2] = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231 * log (t - 10) - 305.0447927307;
  for (gint i = 0; i < 3; i++)
    rgb[i] = CLAMP (rgb[i], 0, 255) / 255.0;
}

static void
gamma_set (Plugin *p, gint kelvin)
{
  GdkDisplay *display = gdk_screen_get_display (p->screen);
  Display *dpy = GDK_SCREEN_XDISPLAY (p->screen);
  XRRScreenResources *res;
  gdouble rgb[3], ref[3];

  kelvin_rgb (kelvin, rgb);
  kelvin_rgb (NEUTRAL_K, ref);   /* so that 6500 K changes nothing */
  gdk_x11_display_error_trap_push (display);
  res = XRRGetScreenResourcesCurrent (dpy, GDK_WINDOW_XID (gdk_screen_get_root_window (p->screen)));
  for (gint i = 0; res != NULL && i < res->ncrtc; i++)
    {
      gint size = XRRGetCrtcGammaSize (dpy, res->crtcs[i]);
      XRRCrtcGamma *g = size > 1 ? XRRAllocGamma (size) : NULL;
      if (g == NULL)
        continue;
      for (gint j = 0; j < size; j++)
        {
          gdouble v = 65535.0 * j / (size - 1);
          g->red[j] = lround (v * MIN (rgb[0] / ref[0], 1));
          g->green[j] = lround (v * MIN (rgb[1] / ref[1], 1));
          g->blue[j] = lround (v * MIN (rgb[2] / ref[2], 1));
        }
      XRRSetCrtcGamma (dpy, res->crtcs[i], g);
      XRRFreeGamma (g);
    }
  if (res != NULL)
    XRRFreeScreenResources (res);
  XFlush (dpy);
  gdk_x11_display_error_trap_pop_ignored (display);
}

/* How much of the night colour to use at a given minute of the day: 0..1. */
static gdouble
night_factor (gint now, gint from, gint to)
{
  gint len = (to - from + 1440) % 1440;
  gint pos = (now - from + 1440) % 1440;
  gdouble ramp;

  if (len == 0)
    return 1;             /* same start and end: the whole day */
  if (pos >= len)
    return 0;
  ramp = MIN (RAMP_MIN, len / 2.0);
  return CLAMP (MIN ((pos + 1) / ramp, (len - pos) / ramp), 0, 1);
}

static gint
now_minutes (void)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  return g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now);
}

static void
night_info_update (Plugin *p)
{
  g_autofree gchar *text = NULL;

  if (p->window == NULL)
    return;
  if (!p->night)
    text = g_strdup ("Off");
  else if (p->applied_k != NEUTRAL_K)
    text = g_strdup_printf ("On, %d K", p->applied_k);
  else
    text = g_strdup_printf ("Starts at %02d:%02d", p->from_min / 60, p->from_min % 60);
  gtk_label_set_text (GTK_LABEL (p->night_info), text);
  gtk_widget_set_sensitive (p->sched_row, p->sched);
}

static void
night_apply (Plugin *p, gboolean force)
{
  gdouble f = !p->night ? 0 : !p->sched ? 1 : night_factor (now_minutes (), p->from_min, p->to_min);
  gint k = p->preview ? p->temp : (gint) lround (NEUTRAL_K - f * (NEUTRAL_K - p->temp));

  /* While active, set it again on every tick: a mode change resets the gamma.
   * While neutral, set it only once, to leave other gamma tools alone. */
  if (k != NEUTRAL_K || p->applied_k != NEUTRAL_K)
    if (force || k != p->applied_k || k != NEUTRAL_K)
      gamma_set (p, k);
  p->applied_k = k;
  gtk_image_set_from_icon_name (GTK_IMAGE (p->icon),
                                k != NEUTRAL_K ? "night-light-symbolic" : "display-brightness-symbolic",
                                GTK_ICON_SIZE_MENU);
  night_info_update (p);
  tooltip_update (p);
}

static gboolean
tick (gpointer data)
{
  night_apply (data, FALSE);
  return G_SOURCE_CONTINUE;
}

/* Show the colour while the slider is held, even if the night light is off. */
static gboolean
warmth_button (GtkWidget *w, GdkEventButton *event, Plugin *p)
{
  p->preview = event->type != GDK_BUTTON_RELEASE;
  night_apply (p, FALSE);
  return FALSE;
}

static void
night_changed (GtkWidget *w, Plugin *p)
{
  if (p->updating)
    return;
  p->sched = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (p->sched_check));
  p->from_min = gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (p->from));
  p->to_min = gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (p->to));
  if (p->conf != NULL)
    {
      xfconf_channel_set_bool (p->conf, "/schedule", p->sched);
      xfconf_channel_set_int (p->conf, "/from", p->from_min);
      xfconf_channel_set_int (p->conf, "/to", p->to_min);
    }
  night_apply (p, FALSE);
}

static void
night_switched (GObject *sw, GParamSpec *spec, Plugin *p)
{
  p->night = gtk_switch_get_active (GTK_SWITCH (sw));
  if (p->conf != NULL)
    xfconf_channel_set_bool (p->conf, "/night-light", p->night);
  night_apply (p, FALSE);
}

/* The slider runs from cool to warm, so the temperature is mirrored. */
static void
warmth_changed (GtkRange *range, Plugin *p)
{
  p->temp = MIN_K + MAX_K - (gint) lround (gtk_range_get_value (range) / 100) * 100;
  if (p->conf != NULL)
    xfconf_channel_set_int (p->conf, "/temperature", p->temp);
  night_apply (p, FALSE);
}

static gchar *
warmth_format (GtkScale *scale, gdouble v, gpointer data)
{
  return g_strdup_printf ("%d K", MIN_K + MAX_K - (gint) lround (v / 100) * 100);
}

static gboolean
time_output (GtkSpinButton *spin, gpointer data)
{
  gint v = gtk_spin_button_get_value_as_int (spin);
  g_autofree gchar *text = g_strdup_printf ("%02d:%02d", v / 60, v % 60);
  if (strcmp (text, gtk_entry_get_text (GTK_ENTRY (spin))) != 0)
    gtk_entry_set_text (GTK_ENTRY (spin), text);
  return TRUE;
}

static gint
time_input (GtkSpinButton *spin, gdouble *value, gpointer data)
{
  gint h, m = 0;
  gint n = sscanf (gtk_entry_get_text (GTK_ENTRY (spin)), "%d:%d", &h, &m);
  if (n < 1 || h < 0 || h > 23 || m < 0 || m > 59)
    return GTK_INPUT_ERROR;
  *value = h * 60 + m;
  return TRUE;
}

static GtkWidget *
time_new (Plugin *p, gint minutes)
{
  GtkWidget *w = gtk_spin_button_new_with_range (0, 1439, 30);
  gtk_spin_button_set_numeric (GTK_SPIN_BUTTON (w), FALSE);   /* allow the ":" */
  gtk_spin_button_set_wrap (GTK_SPIN_BUTTON (w), TRUE);
  gtk_entry_set_width_chars (GTK_ENTRY (w), 5);
  g_signal_connect (w, "output", G_CALLBACK (time_output), NULL);
  g_signal_connect (w, "input", G_CALLBACK (time_input), NULL);
  gtk_spin_button_set_value (GTK_SPIN_BUTTON (w), minutes);
  g_signal_connect (w, "value-changed", G_CALLBACK (night_changed), p);
  return w;
}

/* ---------- level shown while scrolling ---------- */

static void
osd_hide (Plugin *p)
{
  if (p->osd_id != 0)
    g_source_remove (p->osd_id);
  p->osd_id = 0;
  if (p->osd != NULL)
    gtk_widget_hide (p->osd);
}

static gboolean
osd_timeout (gpointer data)
{
  Plugin *p = data;
  p->osd_id = 0;
  osd_hide (p);
  return G_SOURCE_REMOVE;
}

/* GTK hides the tooltip of a widget on every scroll event. So use a tooltip of our own,
 * that GTK does not know about. Its window is a real tooltip window, so it looks right in
 * any theme. There is no getter for that window: ask a widget inside it. */
static void
osd_build (Plugin *p)
{
  GtkWidget *probe = gtk_label_new (NULL);

  p->osd_tip = g_object_new (GTK_TYPE_TOOLTIP, NULL);
  gtk_tooltip_set_custom (p->osd_tip, probe);
  p->osd = gtk_widget_get_toplevel (probe);
  gtk_tooltip_set_custom (p->osd_tip, NULL);
  gtk_window_set_title (GTK_WINDOW (p->osd), "Brightness level");
}

/* Next to the middle of the icon, on the side away from the screen edge.
 * xfce_panel_plugin_position_widget() does not fit here: it uses the minimum size, and the
 * text of a tooltip can wrap, so its minimum size is not the size on the screen. */
static void
osd_show (Plugin *p)
{
  GdkWindow *window = gtk_widget_get_window (p->button);
  GtkAllocation a;
  GtkRequisition size;
  GdkRectangle area;
  gint x, y;

  if (p->osd == NULL)
    osd_build (p);
  osd_update (p);

  gdk_window_get_origin (window, &x, &y);
  gtk_widget_get_allocation (p->button, &a);
  gtk_widget_get_preferred_size (p->osd, NULL, &size);
  gdk_monitor_get_geometry (gdk_display_get_monitor_at_window (gdk_screen_get_display (p->screen), window), &area);
  x += a.x + (a.width - size.width) / 2;
  y += a.y + (a.height - size.height) / 2;
  switch (xfce_panel_plugin_arrow_type (p->panel))
    {
    case GTK_ARROW_UP:    y -= (a.height + size.height) / 2; break;
    case GTK_ARROW_LEFT:  x -= (a.width + size.width) / 2; break;
    case GTK_ARROW_RIGHT: x += (a.width + size.width) / 2; break;
    default:              y += (a.height + size.height) / 2; break;
    }
  x = MAX (MIN (x, area.x + area.width - size.width), area.x);
  y = MAX (MIN (y, area.y + area.height - size.height), area.y);
  gtk_window_move (GTK_WINDOW (p->osd), x, y);
  gtk_widget_show (p->osd);

  if (p->osd_id != 0)
    g_source_remove (p->osd_id);
  p->osd_id = g_timeout_add (OSD_MS, osd_timeout, p);
}

/* ---------- popup and panel button ---------- */

static void
popup_hidden (GtkWidget *w, Plugin *p)
{
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->button), FALSE);
  p->preview = FALSE;    /* closed during a drag: the release may never come */
  night_apply (p, FALSE);
}

static void
popup_build (Plugin *p)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);

  p->window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title (GTK_WINDOW (p->window), "Brightness");
  g_signal_connect (p->window, "hide", G_CALLBACK (popup_hidden), p);
  g_signal_connect (p->window, "delete-event", G_CALLBACK (gtk_widget_hide_on_delete), NULL);
  gtk_container_set_border_width (GTK_CONTAINER (box), 14);
  gtk_widget_set_size_request (box, 300, -1);
  gtk_container_add (GTK_CONTAINER (p->window), box);

  p->monitor_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_container_add (GTK_CONTAINER (box), p->monitor_box);
  gtk_container_add (GTK_CONTAINER (box), gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));

  gtk_container_add (GTK_CONTAINER (head), label_new ("Night light", NULL));
  p->night_info = label_new ("", "dim-label");
  gtk_container_add (GTK_CONTAINER (head), p->night_info);
  p->night_switch = gtk_switch_new ();
  gtk_widget_set_valign (p->night_switch, GTK_ALIGN_CENTER);
  gtk_switch_set_active (GTK_SWITCH (p->night_switch), p->night);
  g_signal_connect (p->night_switch, "notify::active", G_CALLBACK (night_switched), p);
  gtk_box_pack_end (GTK_BOX (head), p->night_switch, FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (box), head);

  p->warmth = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, MIN_K, MAX_K, 100);
  gtk_scale_set_value_pos (GTK_SCALE (p->warmth), GTK_POS_RIGHT);
  gtk_widget_set_tooltip_text (p->warmth, "Warmth: further right is warmer");
  g_signal_connect (p->warmth, "format-value", G_CALLBACK (warmth_format), NULL);
  gtk_range_set_value (GTK_RANGE (p->warmth), MIN_K + MAX_K - p->temp);
  g_signal_connect (p->warmth, "value-changed", G_CALLBACK (warmth_changed), p);
  g_signal_connect (p->warmth, "button-press-event", G_CALLBACK (warmth_button), p);
  g_signal_connect (p->warmth, "button-release-event", G_CALLBACK (warmth_button), p);
  gtk_container_add (GTK_CONTAINER (box), p->warmth);

  p->sched_check = gtk_check_button_new_with_label ("Only at these hours");
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->sched_check), p->sched);
  gtk_container_add (GTK_CONTAINER (box), p->sched_check);
  p->sched_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  p->from = time_new (p, p->from_min);
  p->to = time_new (p, p->to_min);
  gtk_container_add (GTK_CONTAINER (p->sched_row), p->from);
  gtk_container_add (GTK_CONTAINER (p->sched_row), label_new ("to", NULL));
  gtk_container_add (GTK_CONTAINER (p->sched_row), p->to);
  gtk_container_add (GTK_CONTAINER (box), p->sched_row);
  g_signal_connect (p->sched_check, "toggled", G_CALLBACK (night_changed), p);

  gtk_widget_show_all (box);
  monitors_build (p);
  night_info_update (p);
}

static gboolean
button_pressed (GtkWidget *w, GdkEventButton *event, Plugin *p)
{
  if (event->button != 1 || event->type != GDK_BUTTON_PRESS || (event->state & GDK_CONTROL_MASK))
    return FALSE;
  osd_hide (p);
  if (p->window == NULL)
    popup_build (p);
  if (gtk_widget_get_visible (p->window))
    {
      gtk_widget_hide (p->window);
      return TRUE;
    }
  monitors_read (p);      /* the monitor's own buttons may have changed it */
  xfce_panel_plugin_popup_window (p->panel, GTK_WINDOW (p->window), NULL);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->button), TRUE);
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
        monitor_run (m);
    }
  /* The popup has its own numbers, in the same place. */
  if (p->monitors != NULL && (p->window == NULL || !gtk_widget_get_visible (p->window)))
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

static void
plugin_free (XfcePanelPlugin *panel, Plugin *p)
{
  g_signal_handler_disconnect (p->screen, p->screen_handler);
  g_source_remove (p->tick_id);
  if (p->rescan_id != 0)
    g_source_remove (p->rescan_id);
  osd_hide (p);
  g_clear_object (&p->osd_tip);
  g_cancellable_cancel (p->cancel);
  g_object_unref (p->cancel);
  if (p->applied_k != NEUTRAL_K)
    gamma_set (p, NEUTRAL_K);
  if (p->window != NULL)
    {
      g_signal_handlers_disconnect_by_func (p->window, popup_hidden, p);
      gtk_widget_destroy (p->window);
    }
  g_list_free_full (p->monitors, monitor_drop);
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

  /* A remote session has no real monitor, and must not change those of the local seat. */
  if (g_getenv ("XRDP_SESSION") != NULL || !GDK_IS_X11_DISPLAY (gdk_display_get_default ()))
    {
      gtk_widget_hide (GTK_WIDGET (panel));
      return;
    }

  p = g_new0 (Plugin, 1);
  p->panel = panel;
  p->screen = gtk_widget_get_screen (GTK_WIDGET (panel));
  p->cancel = g_cancellable_new ();
  p->applied_k = NEUTRAL_K;
  p->sched = TRUE;
  p->temp = 4500;
  p->from_min = 18 * 60;
  p->to_min = 6 * 60;
  if (xfconf_init (NULL))
    {
      p->conf = xfconf_channel_new_with_property_base ("xfce4-panel", xfce_panel_plugin_get_property_base (panel));
      p->linked = xfconf_channel_get_bool (p->conf, "/linked", p->linked);
      p->night = xfconf_channel_get_bool (p->conf, "/night-light", p->night);
      p->sched = xfconf_channel_get_bool (p->conf, "/schedule", p->sched);
      p->temp = CLAMP (xfconf_channel_get_int (p->conf, "/temperature", p->temp), MIN_K, MAX_K);
      p->from_min = CLAMP (xfconf_channel_get_int (p->conf, "/from", p->from_min), 0, 1439);
      p->to_min = CLAMP (xfconf_channel_get_int (p->conf, "/to", p->to_min), 0, 1439);
    }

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
