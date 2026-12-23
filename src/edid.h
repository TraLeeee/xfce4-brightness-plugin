/* Reading the EDID block, which a monitor uses to say what it is. Every function takes NULL. */

#ifndef EDID_H
#define EDID_H

#include <glib.h>

#define EDID_SIZE 128    /* the first block: enough to tell one monitor from another */

/* The name that the monitor gives itself, or NULL. Free it with g_free(). */
gchar *edid_model (GBytes *edid);

/* The first block as 256 hex digits, which is how ddcutil --edid wants it. NULL: no EDID. */
gchar *edid_hex (GBytes *edid);

/* TRUE if both are there and belong to the same monitor. */
gboolean edid_same (GBytes *a, GBytes *b);

#endif
