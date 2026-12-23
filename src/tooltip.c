/* The normal tooltip of the icon, and the level that is shown while scrolling on it. */

#include <glib/gi18n-lib.h>

#include "plugin.h"

#define OSD_MS 1500      /* how long the level stays visible after the last scroll step */

/* One line per monitor. The name is left out only if there is a single monitor. */
static void
osd_update (Plugin *p)
{
  GString *s = g_string_new (NULL);
  gint n = 1;

  for (GList *l = p->monitors; l != NULL; l = l->next, n++)
    {
      gint level = monitor_level (l->data);
      if (n > 1)
        g_string_append_c (s, '\n');
      if (p->monitors->next != NULL)
        g_string_append_printf (s, _("Monitor %d: "), n);
      if (level >= 0)
        g_string_append_printf (s, "%d%%", level);
      else
        g_string_append (s, _("unknown"));
    }
  gtk_tooltip_set_text (p->osd_tip, s->str);
  g_string_free (s, TRUE);
}

void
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
      g_string_append_printf (s, _("Monitor %d: "), n);
      if (m->value >= 0)
        g_string_append_printf (s, "%d%%\n", m->value);
      else
        g_string_append_printf (s, "%s\n", _("unknown"));
    }
  if (p->night.target_k != NIGHT_NEUTRAL_K)
    g_string_append_printf (s, _("Night light: %d K"), p->night.target_k);
  else
    g_string_append (s, p->night.on ? _("Night light: waiting") : _("Night light: off"));
  gtk_widget_set_tooltip_text (p->button, s->str);
  g_string_free (s, TRUE);
}

void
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
void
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

void
osd_destroy (Plugin *p)
{
  osd_hide (p);
  g_clear_object (&p->osd_tip);
  p->osd = NULL;
}
