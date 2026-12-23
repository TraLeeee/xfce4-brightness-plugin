/* Brightness is VCP feature 10: `ddcutil --bus N getvcp 10` and `setvcp 10 VALUE`. */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <grp.h>
#include <sys/stat.h>
#include <gio/gio.h>
#include <glib/gi18n-lib.h>

#include "connector.h"
#include "display.h"
#include "edid.h"
#include "monitor.h"

static void monitor_run (Monitor *m);

/* ---------- the list ---------- */

static Monitor *
monitor_new (const gchar *output, MonitorFunc changed, gpointer data)
{
  Monitor *m = g_new0 (Monitor, 1);

  m->refs = 1;
  m->output = g_strdup (output);
  m->bus = m->value = m->target = m->sent = -1;
  m->max = 100;
  m->changed = changed;
  m->data = data;
  m->cancel = g_cancellable_new ();
  return m;
}

static Monitor *monitor_ref (Monitor *m) { m->refs++; return m; }

static void
monitor_unref (Monitor *m)
{
  if (--m->refs > 0)
    return;
  g_free (m->output);
  g_free (m->model);
  g_free (m->edid);
  g_free (m->error);
  g_object_unref (m->cancel);
  g_free (m);
}

/* A running command keeps the monitor alive until it ends, but says nothing any more. */
static void
monitor_remove (gpointer data)
{
  Monitor *m = data;

  m->changed = NULL;
  g_cancellable_cancel (m->cancel);
  monitor_unref (m);
}

static gint
monitor_cmp (gconstpointer a, gconstpointer b)
{
  return ((const Monitor *) a)->x - ((const Monitor *) b)->x;
}

GList *
monitors_update (GList *old, GList *outputs, const gchar *sysfs, MonitorFunc changed, gpointer data)
{
  GList *fresh = NULL;

  for (GList *l = outputs; l != NULL; l = l->next)
    {
      const Output *o = l->data;
      gint bus = connector_find_bus (sysfs, o->name, o->edid);
      g_autofree gchar *hex = edid_hex (o->edid);
      Monitor *m = NULL;

      /* The same monitor on the same output: keep it. A new one would start a second
       * command on the bus while the first still runs, and forget the value that waits. */
      for (GList *k = old; k != NULL && m == NULL; k = k->next)
        {
          Monitor *known = k->data;
          if (strcmp (known->output, o->name) == 0 && known->bus == bus && g_strcmp0 (known->edid, hex) == 0)
            m = known;
        }
      if (m != NULL)
        old = g_list_remove (old, m);
      else
        {
          m = monitor_new (o->name, changed, data);
          m->bus = bus;
          m->edid = g_steal_pointer (&hex);
          m->model = edid_model (o->edid);
        }
      m->x = o->x;
      fresh = g_list_insert_sorted (fresh, m, monitor_cmp);
    }
  g_list_free_full (old, monitor_remove);
  return fresh;
}

void
monitors_free (GList *monitors)
{
  g_list_free_full (monitors, monitor_remove);
}

gint
monitor_level (const Monitor *m)
{
  return m->target >= 0 ? m->target : m->value;
}

/* ---------- commands ---------- */

static void
monitor_notify (Monitor *m)
{
  if (m->changed != NULL)
    m->changed (m, m->data);
}

/* Takes text over. */
static void
monitor_fail (Monitor *m, gchar *text)
{
  g_free (m->error);
  m->error = text;
}

/* Why the user may not open the bus. The device says which group may. */
static gchar *
permission_problem (const gchar *dev)
{
  struct stat st;
  struct group *group = stat (dev, &st) == 0 && st.st_gid != 0 ? getgrgid (st.st_gid) : NULL;

  if (group != NULL)
    return g_strdup_printf (_("No permission for %s. Log out and in again. If that does not help, "
                              "add your user to the %s group."), dev, group->gr_name);
  return g_strdup_printf (_("No permission for %s. Log out and in again. If that does not help, "
                            "the udev rule of ddcutil is missing."), dev);
}

/* What stands in the way of a command, or NULL. */
static gchar *
monitor_problem (const Monitor *m, gboolean real_tool)
{
  g_autofree gchar *dev = g_strdup_printf ("/dev/i2c-%d", m->bus);

  if (m->bus < 0)
    return m->edid == NULL ? g_strdup (_("This output has no DDC/CI bus.")) : NULL;
  if (!real_tool)
    return NULL;
  if (access (dev, F_OK) != 0)
    return g_strdup (_("The i2c-dev kernel module is not loaded."));
  if (access (dev, R_OK | W_OK) != 0)
    return permission_problem (dev);
  return NULL;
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
  if (m->changed == NULL)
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
    monitor_fail (m, g_strdup (_("No answer. Is the monitor on, with DDC/CI enabled in its menu?")));

  if (m->target == m->sent || !ok)
    m->target = -1;
  m->sent = -1;
  if (m->target >= 0)
    monitor_run (m);
  monitor_notify (m);
  monitor_unref (m);
}

/* Write m->target if there is one, otherwise read the current value. */
static void
monitor_run (Monitor *m)
{
  const gchar *tool = g_getenv ("BRIGHTNESS_DDCUTIL");   /* another ddcutil, for tests */
  g_autofree gchar *bus = g_strdup_printf ("%d", m->bus);
  g_autofree gchar *val = g_strdup_printf ("%ld", lround (m->target * m->max / 100.0));
  g_autofree gchar *problem = NULL;
  g_autoptr (GSubprocess) proc = NULL;
  const gchar *argv[8];
  gint n = 0;

  if (m->busy)
    return;
  problem = monitor_problem (m, tool == NULL);
  if (problem == NULL)
    {
      argv[n++] = tool != NULL ? tool : "ddcutil";
      /* With a bus ddcutil goes straight to the monitor. Without, it has to look for it. */
      argv[n++] = m->bus >= 0 ? "--bus" : "--edid";
      argv[n++] = m->bus >= 0 ? bus : m->edid;
      if (m->target >= 0)
        {
          argv[n++] = "--noverify";
          argv[n++] = "setvcp";
          argv[n++] = "10";
          argv[n++] = val;
        }
      else
        {
          argv[n++] = "--terse";
          argv[n++] = "getvcp";
          argv[n++] = "10";
        }
      argv[n] = NULL;

      m->sent = m->target;
      proc = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
      if (proc != NULL)
        {
          m->busy = TRUE;
          g_subprocess_communicate_utf8_async (proc, NULL, m->cancel, monitor_done, monitor_ref (m));
          return;
        }
      problem = g_strdup (_("Cannot run ddcutil. Is it installed?"));
    }
  monitor_fail (m, g_steal_pointer (&problem));
  m->target = m->sent = -1;
  monitor_notify (m);
}

void
monitor_read (Monitor *m)
{
  monitor_run (m);
}

void
monitor_set (Monitor *m, gint percent)
{
  m->target = CLAMP (percent, 0, 100);
  if (!m->busy)
    monitor_run (m);
}
