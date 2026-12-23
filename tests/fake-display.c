#include "fake-display.h"

GList *fake_outputs;
gint fake_writes;
gdouble fake_rgb[3] = { 1, 1, 1 };

Output *
fake_output (const gchar *name, gint x, GBytes *edid)
{
  Output *o = g_new0 (Output, 1);
  o->name = g_strdup (name);
  o->x = x;
  o->edid = edid != NULL ? g_bytes_ref (edid) : NULL;
  return o;
}

gboolean
display_supported (GdkDisplay *display)
{
  return TRUE;
}

GList *
display_outputs (GdkScreen *screen)
{
  GList *copy = NULL;
  for (GList *l = fake_outputs; l != NULL; l = l->next)
    {
      const Output *o = l->data;
      copy = g_list_append (copy, fake_output (o->name, o->x, o->edid));
    }
  return copy;
}

static void
output_free (gpointer data)
{
  Output *o = data;
  g_free (o->name);
  g_clear_pointer (&o->edid, g_bytes_unref);
  g_free (o);
}

void
display_outputs_free (GList *outputs)
{
  g_list_free_full (outputs, output_free);
}

void
display_set_tint (GdkScreen *screen, const gdouble rgb[3])
{
  for (gint i = 0; i < 3; i++)
    fake_rgb[i] = rgb[i];
  fake_writes++;
}
