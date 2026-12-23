/* The monitors and their brightness, over DDC/CI with the ddcutil program.
 *
 * A command is always asynchronous, and a monitor runs one at a time. While it runs, only the
 * newest wanted value is kept, so a drag on a slider does not queue up. No widgets in here. */

#ifndef MONITOR_H
#define MONITOR_H

#include <glib.h>

typedef struct _Monitor Monitor;
typedef void (*MonitorFunc) (Monitor *m, gpointer data);

struct _Monitor {
  /* What it is. */
  gchar *output;         /* name of the display server, e.g. HDMI-1 */
  gchar *model;          /* from the EDID, NULL: unknown */
  gint x;                /* left edge on the screen */
  gint bus;              /* I2C bus, -1: not found, then ddcutil looks for the EDID itself */
  gchar *edid;           /* hex digits for ddcutil, NULL: unknown */

  /* What to show. Read only: change it with monitor_set(). */
  gint value;            /* percentage, -1: unknown */
  gint target;           /* wanted percentage, -1: none */
  gchar *error;          /* NULL: none */

  /* Private. */
  gint max;              /* the monitor's own value for 100% */
  gint sent;             /* percentage being written, -1: reading */
  gboolean busy;
  gint refs;
  MonitorFunc changed;   /* NULL once the monitor was removed */
  gpointer data;
  gpointer cancel;
};

/* The monitors for a list of Output, left to right. A monitor of the old list that is still
 * there is kept as it is, with its value and its running command; the others are removed.
 * changed is called when a value or an error changes. sysfs: see connector.h. */
GList *monitors_update (GList *old, GList *outputs, const gchar *sysfs, MonitorFunc changed, gpointer data);
void monitors_free (GList *monitors);

/* The percentage to show: the wanted one while it is still being written. -1: unknown. */
gint monitor_level (const Monitor *m);

/* Ask the monitor for its value. Does nothing while a command runs. */
void monitor_read (Monitor *m);

/* Write a new value, 0..100. */
void monitor_set (Monitor *m, gint percent);

#endif
