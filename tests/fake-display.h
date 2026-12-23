/* A screen that only remembers what it was told. Stands in for src/display-x11.c. */
#include "display.h"

extern GList *fake_outputs;     /* Output: what display_outputs() answers */
extern gint fake_writes;        /* number of display_set_tint() calls */
extern gdouble fake_rgb[3];     /* the last tint */

Output *fake_output (const gchar *name, gint x, GBytes *edid);
