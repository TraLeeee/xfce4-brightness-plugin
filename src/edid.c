#include <string.h>

#include "edid.h"

/* The first block, or NULL if there is less than one. */
static const guchar *
edid_block (GBytes *edid)
{
  gsize len = 0;
  const guchar *raw = edid != NULL ? g_bytes_get_data (edid, &len) : NULL;
  return len >= EDID_SIZE ? raw : NULL;
}

gchar *
edid_model (GBytes *edid)
{
  const guchar *raw = edid_block (edid);

  if (raw == NULL)
    return NULL;
  /* Four descriptors of 18 bytes. The one with tag 0xfc holds the name, ended by a newline. */
  for (gint off = 54; off <= 108; off += 18)
    {
      const guchar *d = raw + off;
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

gchar *
edid_hex (GBytes *edid)
{
  const guchar *raw = edid_block (edid);
  GString *s;

  if (raw == NULL)
    return NULL;
  s = g_string_sized_new (2 * EDID_SIZE);
  for (gint i = 0; i < EDID_SIZE; i++)
    g_string_append_printf (s, "%02x", raw[i]);
  return g_string_free (s, FALSE);
}

gboolean
edid_same (GBytes *a, GBytes *b)
{
  const guchar *x = edid_block (a), *y = edid_block (b);
  return x != NULL && y != NULL && memcmp (x, y, EDID_SIZE) == 0;
}
