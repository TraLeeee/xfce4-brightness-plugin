/* What the plugin needs from the display server: the list of outputs and a colour tint.
 * display-x11.c is the only implementation, and the only file that talks to X11. */

#ifndef DISPLAY_H
#define DISPLAY_H

#include <gdk/gdk.h>

typedef struct {
  gchar *name;           /* name of the display server, e.g. HDMI-1 */
  gint x;                /* left edge on the screen, to put the monitors in order */
  GBytes *edid;          /* NULL: the display server does not know it */
} Output;

gboolean display_supported (GdkDisplay *display);

/* The outputs that show a picture now. */
GList *display_outputs (GdkScreen *screen);
void display_outputs_free (GList *outputs);

/* Multiply the colours of every output by rgb, each 0..1. All 1: back to how they were. */
void display_set_tint (GdkScreen *screen, const gdouble rgb[3]);

#endif
