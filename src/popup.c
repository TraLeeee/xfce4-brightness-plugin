/* The popup: one brightness slider per monitor, and the night light settings. */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <glib/gi18n-lib.h>

#include "plugin.h"

/* xfce4-panel 4.20 shows a window like a menu by itself. For older panels, the code under
 * OWN_POPUP does the same. Build with -DBRIGHTNESS_OWN_POPUP to try it on a new panel. */
#if !LIBXFCE4PANEL_CHECK_VERSION (4, 19, 0) || defined (BRIGHTNESS_OWN_POPUP)
#define OWN_POPUP 1
#endif

typedef struct {
  Plugin *p;
  Monitor *m;
  GtkWidget *scale, *status;
} Row;

static GtkWidget *
label_new (const gchar *text, const gchar *css_class)
{
  GtkWidget *w = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (w), 0);
  if (css_class != NULL)
    gtk_style_context_add_class (gtk_widget_get_style_context (w), css_class);
  return w;
}

/* ---------- monitors ---------- */

static void
row_show (Row *r)
{
  Monitor *m = r->m;

  /* Do not move the slider under the pointer while a newer value waits. */
  if (m->value >= 0 && m->target < 0)
    {
      r->p->updating = TRUE;
      gtk_range_set_value (GTK_RANGE (r->scale), m->value);
      r->p->updating = FALSE;
    }
  gtk_widget_set_sensitive (r->scale, m->value >= 0);
  gtk_label_set_text (GTK_LABEL (r->status), m->error != NULL ? m->error : m->value < 0 ? _("Reading…") : "");
  gtk_widget_set_visible (r->status, m->error != NULL || m->value < 0);
}

void
popup_monitor_changed (Plugin *p, Monitor *m)
{
  for (GList *l = p->rows; l != NULL; l = l->next)
    if (((Row *) l->data)->m == m)
      row_show (l->data);
}

static void
scale_changed (GtkRange *range, Row *r)
{
  Plugin *p = r->p;
  gint v = (gint) lround (gtk_range_get_value (range));

  if (p->updating)
    return;
  monitor_set (r->m, v);
  if (!p->linked)
    return;
  for (GList *l = p->rows; l != NULL; l = l->next)
    {
      Row *o = l->data;
      if (o == r || o->m->value < 0)
        continue;
      p->updating = TRUE;
      gtk_range_set_value (GTK_RANGE (o->scale), v);
      p->updating = FALSE;
      monitor_set (o->m, v);
    }
}

static gchar *
percent_format (GtkScale *scale, gdouble v, gpointer data)
{
  return g_strdup_printf ("%d%%", (gint) lround (v));
}

static void
linked_toggled (GtkToggleButton *b, Plugin *p)
{
  p->linked = gtk_toggle_button_get_active (b);
  plugin_save_bool (p, "/linked", p->linked);
}

/* The rows point at monitors of the old list, which may be gone: do not use them here. */
static void
rows_clear (Plugin *p)
{
  if (p->monitor_box != NULL)
    gtk_container_foreach (GTK_CONTAINER (p->monitor_box), (GtkCallback) gtk_widget_destroy, NULL);
  g_list_free_full (p->rows, g_free);
  p->rows = NULL;
}

void
popup_monitors_changed (Plugin *p)
{
  gint n = 1;

  rows_clear (p);
  if (p->monitor_box == NULL)
    return;
  if (p->monitors == NULL)
    gtk_container_add (GTK_CONTAINER (p->monitor_box), label_new (_("No monitor found."), "dim-label"));

  for (GList *l = p->monitors; l != NULL; l = l->next, n++)
    {
      Row *r = g_new0 (Row, 1);
      Monitor *m = l->data;
      /* Monitor 1 · DELL U2415 */
      g_autofree gchar *title = g_strdup_printf (_("Monitor %d  ·  %s"), n, m->model != NULL ? m->model : m->output);
      GtkWidget *name = label_new (title, NULL);

      r->p = p;
      r->m = m;
      p->rows = g_list_append (p->rows, r);
      gtk_widget_set_tooltip_text (name, m->output);
      r->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
      gtk_scale_set_value_pos (GTK_SCALE (r->scale), GTK_POS_RIGHT);
      gtk_range_set_round_digits (GTK_RANGE (r->scale), 0);
      g_signal_connect (r->scale, "format-value", G_CALLBACK (percent_format), NULL);
      g_signal_connect (r->scale, "value-changed", G_CALLBACK (scale_changed), r);
      r->status = label_new ("", "dim-label");
      gtk_label_set_line_wrap (GTK_LABEL (r->status), TRUE);
      gtk_label_set_max_width_chars (GTK_LABEL (r->status), 34);

      gtk_container_add (GTK_CONTAINER (p->monitor_box), name);
      gtk_container_add (GTK_CONTAINER (p->monitor_box), r->scale);
      gtk_container_add (GTK_CONTAINER (p->monitor_box), r->status);
    }

  if (n > 2)
    {
      GtkWidget *link = gtk_check_button_new_with_label (_("Change all monitors together"));
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (link), p->linked);
      g_signal_connect (link, "toggled", G_CALLBACK (linked_toggled), p);
      gtk_container_add (GTK_CONTAINER (p->monitor_box), link);
    }
  gtk_widget_show_all (p->monitor_box);
  g_list_foreach (p->rows, (GFunc) row_show, NULL);
}

/* ---------- night light ---------- */

void
popup_night_changed (Plugin *p)
{
  const Night *n = &p->night;
  g_autofree gchar *text = NULL;

  if (p->window == NULL)
    return;
  if (!n->on)
    text = g_strdup (_("Off"));
  else if (n->target_k != NIGHT_NEUTRAL_K)
    text = g_strdup_printf (_("On, %d K"), n->target_k);
  else
    text = g_strdup_printf (_("Starts at %02d:%02d"), n->from_min / 60, n->from_min % 60);
  gtk_label_set_text (GTK_LABEL (p->night_info), text);
  gtk_widget_set_sensitive (p->sched_row, n->sched);
}

/* Show the colour while the slider is held, even if the night light is off. */
static gboolean
warmth_button (GtkWidget *w, GdkEventButton *event, Plugin *p)
{
  p->night.preview = event->type != GDK_BUTTON_RELEASE;
  night_apply (&p->night, FALSE);
  return FALSE;
}

static void
sched_changed (GtkWidget *w, Plugin *p)
{
  Night *n = &p->night;

  n->sched = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (p->sched_check));
  n->from_min = gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (p->from));
  n->to_min = gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (p->to));
  plugin_save_bool (p, "/schedule", n->sched);
  plugin_save_int (p, "/from", n->from_min);
  plugin_save_int (p, "/to", n->to_min);
  night_apply (n, FALSE);
}

static void
night_switched (GObject *sw, GParamSpec *spec, Plugin *p)
{
  p->night.on = gtk_switch_get_active (GTK_SWITCH (sw));
  plugin_save_bool (p, "/night-light", p->night.on);
  night_apply (&p->night, FALSE);
}

/* The slider runs from cool to warm, so the temperature is mirrored. */
static gint
warmth_kelvin (gdouble v)
{
  return NIGHT_MIN_K + NIGHT_MAX_K - (gint) lround (v / 100) * 100;
}

static void
warmth_changed (GtkRange *range, Plugin *p)
{
  p->night.temp = warmth_kelvin (gtk_range_get_value (range));
  plugin_save_int (p, "/temperature", p->night.temp);
  night_apply (&p->night, FALSE);
}

static gchar *
warmth_format (GtkScale *scale, gdouble v, gpointer data)
{
  return g_strdup_printf (_("%d K"), warmth_kelvin (v));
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
  g_signal_connect (w, "value-changed", G_CALLBACK (sched_changed), p);
  return w;
}

/* ---------- the window ---------- */

#ifdef OWN_POPUP

/* While the popup is open it gets every click, also those outside of it. */
static gboolean
popup_pressed (GtkWidget *window, GdkEventButton *event, Plugin *p)
{
  GdkWindow *under = gdk_device_get_window_at_position (event->device, NULL, NULL);

  if (under != NULL && gdk_window_get_effective_toplevel (under) == gtk_widget_get_window (window))
    return FALSE;
  gtk_widget_hide (window);
  return TRUE;
}

static gboolean
popup_key (GtkWidget *window, GdkEventKey *event, Plugin *p)
{
  if (event->keyval != GDK_KEY_Escape)
    return FALSE;
  gtk_widget_hide (window);
  return TRUE;
}

static void
popup_setup (Plugin *p)
{
  GtkWindow *w = GTK_WINDOW (p->window);

  gtk_window_set_type_hint (w, GDK_WINDOW_TYPE_HINT_UTILITY);
  gtk_window_set_decorated (w, FALSE);
  gtk_window_set_resizable (w, FALSE);
  gtk_window_set_skip_taskbar_hint (w, TRUE);
  gtk_window_set_skip_pager_hint (w, TRUE);
  gtk_window_set_keep_above (w, TRUE);
  gtk_window_stick (w);
  g_signal_connect (w, "button-press-event", G_CALLBACK (popup_pressed), p);
  g_signal_connect (w, "key-press-event", G_CALLBACK (popup_key), p);
}

static void
popup_show (Plugin *p)
{
  GdkSeat *seat = gdk_display_get_default_seat (gtk_widget_get_display (p->window));
  gint x, y;

  xfce_panel_plugin_block_autohide (p->panel, TRUE);
  p->blocking = TRUE;
  xfce_panel_plugin_position_widget (p->panel, p->window, NULL, &x, &y);
  gtk_window_move (GTK_WINDOW (p->window), x, y);
  gtk_widget_show (p->window);

  /* The grab is refused until the window is on the screen: try for a quarter of a second. */
  for (gint i = 0; i < 25 && !p->grabbed; i++)
    {
      p->grabbed = gdk_seat_grab (seat, gtk_widget_get_window (p->window), GDK_SEAT_CAPABILITY_ALL, TRUE,
                                  NULL, NULL, NULL, NULL) == GDK_GRAB_SUCCESS;
      if (!p->grabbed)
        g_usleep (10000);
    }
}

static void
popup_release (Plugin *p)
{
  if (p->grabbed)
    gdk_seat_ungrab (gdk_display_get_default_seat (gtk_widget_get_display (p->window)));
  if (p->blocking)
    xfce_panel_plugin_block_autohide (p->panel, FALSE);
  p->grabbed = p->blocking = FALSE;
}

#else

static void popup_setup (Plugin *p) {}
static void popup_release (Plugin *p) {}

static void
popup_show (Plugin *p)
{
  xfce_panel_plugin_popup_window (p->panel, GTK_WINDOW (p->window), NULL);
}

#endif

static void
popup_hidden (GtkWidget *w, Plugin *p)
{
  popup_release (p);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->button), FALSE);
  p->night.preview = FALSE;    /* closed during a drag: the release may never come */
  night_apply (&p->night, FALSE);
}

void
popup_build (Plugin *p)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);

  p->window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title (GTK_WINDOW (p->window), "Brightness");
  g_signal_connect (p->window, "hide", G_CALLBACK (popup_hidden), p);
  g_signal_connect (p->window, "delete-event", G_CALLBACK (gtk_widget_hide_on_delete), NULL);
  popup_setup (p);
  gtk_container_set_border_width (GTK_CONTAINER (box), 14);
  gtk_widget_set_size_request (box, 300, -1);
  gtk_container_add (GTK_CONTAINER (p->window), box);

  p->monitor_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_container_add (GTK_CONTAINER (box), p->monitor_box);
  gtk_container_add (GTK_CONTAINER (box), gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));

  gtk_container_add (GTK_CONTAINER (head), label_new (_("Night light"), NULL));
  p->night_info = label_new ("", "dim-label");
  gtk_container_add (GTK_CONTAINER (head), p->night_info);
  p->night_switch = gtk_switch_new ();
  gtk_widget_set_valign (p->night_switch, GTK_ALIGN_CENTER);
  gtk_switch_set_active (GTK_SWITCH (p->night_switch), p->night.on);
  g_signal_connect (p->night_switch, "notify::active", G_CALLBACK (night_switched), p);
  gtk_box_pack_end (GTK_BOX (head), p->night_switch, FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (box), head);

  p->warmth = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, NIGHT_MIN_K, NIGHT_MAX_K, 100);
  gtk_scale_set_value_pos (GTK_SCALE (p->warmth), GTK_POS_RIGHT);
  gtk_widget_set_tooltip_text (p->warmth, _("Warmth: further right is warmer"));
  g_signal_connect (p->warmth, "format-value", G_CALLBACK (warmth_format), NULL);
  gtk_range_set_value (GTK_RANGE (p->warmth), NIGHT_MIN_K + NIGHT_MAX_K - p->night.temp);
  g_signal_connect (p->warmth, "value-changed", G_CALLBACK (warmth_changed), p);
  g_signal_connect (p->warmth, "button-press-event", G_CALLBACK (warmth_button), p);
  g_signal_connect (p->warmth, "button-release-event", G_CALLBACK (warmth_button), p);
  gtk_container_add (GTK_CONTAINER (box), p->warmth);

  p->sched_check = gtk_check_button_new_with_label (_("Only at these hours"));
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->sched_check), p->night.sched);
  gtk_container_add (GTK_CONTAINER (box), p->sched_check);
  p->sched_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  p->from = time_new (p, p->night.from_min);
  p->to = time_new (p, p->night.to_min);
  gtk_container_add (GTK_CONTAINER (p->sched_row), p->from);
  /* between the two times: 18:00 to 06:00 */
  gtk_container_add (GTK_CONTAINER (p->sched_row), label_new (_("to"), NULL));
  gtk_container_add (GTK_CONTAINER (p->sched_row), p->to);
  gtk_container_add (GTK_CONTAINER (box), p->sched_row);
  g_signal_connect (p->sched_check, "toggled", G_CALLBACK (sched_changed), p);

  gtk_widget_show_all (box);
  popup_monitors_changed (p);
  popup_night_changed (p);
}

gboolean
popup_visible (Plugin *p)
{
  return p->window != NULL && gtk_widget_get_visible (p->window);
}

void
popup_open (Plugin *p)
{
  if (p->window == NULL)
    popup_build (p);
  popup_show (p);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (p->button), TRUE);
}

void
popup_close (Plugin *p)
{
  if (p->window != NULL)
    gtk_widget_hide (p->window);
}

void
popup_destroy (Plugin *p)
{
  if (p->window == NULL)
    return;
  popup_release (p);
  g_signal_handlers_disconnect_by_func (p->window, popup_hidden, p);
  rows_clear (p);
  gtk_widget_destroy (p->window);
  p->window = p->monitor_box = NULL;
}
