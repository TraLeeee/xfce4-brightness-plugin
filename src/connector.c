/* The display server and the kernel do not agree on the name of an output: it depends on the
 * Xorg driver, and with two graphics cards the same name can be there twice. The EDID is the
 * same on both sides, so that is tried first, and the name only settles what is left. */

#include <stdlib.h>
#include <string.h>

#include "connector.h"
#include "edid.h"

/* "i2c-6" or "../../../i2c-6" -> 6 */
static gint
bus_number (const gchar *path)
{
  g_autofree gchar *base = g_path_get_basename (path);
  return g_str_has_prefix (base, "i2c-") && g_ascii_isdigit (base[4]) ? atoi (base + 4) : -1;
}

/* The connector either links to its bus, or the bus is a directory inside it. */
static gint
connector_bus (const gchar *path)
{
  g_autofree gchar *ddc = g_build_filename (path, "ddc", NULL);
  g_autofree gchar *link = g_file_read_link (ddc, NULL);
  GDir *dir;
  const gchar *entry;
  gint bus = -1;

  if (link != NULL)
    return bus_number (link);
  dir = g_dir_open (path, 0, NULL);
  while (dir != NULL && bus < 0 && (entry = g_dir_read_name (dir)) != NULL)
    bus = bus_number (entry);
  if (dir != NULL)
    g_dir_close (dir);
  return bus;
}

static GBytes *
connector_edid (const gchar *path)
{
  g_autofree gchar *file = g_build_filename (path, "edid", NULL);
  gchar *raw = NULL;
  gsize len = 0;

  return g_file_get_contents (file, &raw, &len, NULL) ? g_bytes_new_take (raw, len) : NULL;
}

static gboolean
connector_connected (const gchar *path)
{
  g_autofree gchar *file = g_build_filename (path, "status", NULL);
  g_autofree gchar *text = NULL;

  return g_file_get_contents (file, &text, NULL, NULL) && g_str_has_prefix (text, "connected");
}

/* kernel: the name without the card, e.g. HDMI-A-1 from card0-HDMI-A-1 */
static gboolean
name_matches (const gchar *output, const gchar *kernel)
{
  /* The kernel says HDMI-A-1 where the modesetting driver of Xorg says HDMI-1. */
  if (g_str_has_prefix (kernel, "HDMI-A-") && g_str_has_prefix (output, "HDMI-"))
    return strcmp (output + 5, kernel + 7) == 0;
  return strcmp (output, kernel) == 0;
}

/* How sure it is that this connector is the output. Below 2: it is not. */
static gint
connector_score (const gchar *path, const gchar *kernel, const gchar *output, GBytes *edid)
{
  g_autoptr (GBytes) own = connector_edid (path);

  return (edid_same (edid, own) ? 4 : 0)
         + (name_matches (output, kernel) ? 2 : 0)
         + (connector_connected (path) ? 1 : 0);
}

gint
connector_find_bus (const gchar *sysfs, const gchar *output, GBytes *edid)
{
  GDir *dir = g_dir_open (sysfs, 0, NULL);
  GList *entries = NULL;
  const gchar *entry;
  g_autofree gchar *best = NULL;
  gint best_score = 1;

  if (dir == NULL)
    return -1;
  /* In order, so that the answer is the same every time. */
  while ((entry = g_dir_read_name (dir)) != NULL)
    if (g_str_has_prefix (entry, "card") && strchr (entry, '-') != NULL)
      entries = g_list_insert_sorted (entries, g_strdup (entry), (GCompareFunc) strcmp);
  g_dir_close (dir);

  for (GList *l = entries; l != NULL; l = l->next)
    {
      g_autofree gchar *path = g_build_filename (sysfs, l->data, NULL);
      gint score = connector_score (path, strchr (l->data, '-') + 1, output, edid);
      if (score > best_score)
        {
          g_free (best);
          best = g_steal_pointer (&path);
          best_score = score;
        }
    }
  g_list_free_full (entries, g_free);
  return best != NULL ? connector_bus (best) : -1;
}
