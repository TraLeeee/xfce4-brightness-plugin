/* Tests that need no screen and no monitor: make check
 * ddcutil, /sys/class/drm and the display server are fakes, the code under test is the real one. */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "connector.h"
#include "edid.h"
#include "fake-display.h"
#include "monitor.h"
#include "night.h"

static gint failed;
static gchar *dir;       /* a directory for this run: the fake /sys and the files of the fake ddcutil */
static gint changes;     /* number of calls from a monitor */
static gint minute;      /* the fake time of day */

static void
check (const gchar *what, gboolean ok)
{
  g_print ("%s  %s\n", ok ? "PASS" : "FAIL", what);
  failed += !ok;
}

static void
wait_ms (gint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;
  while (g_get_monotonic_time () < end)
    {
      while (g_main_context_iteration (NULL, FALSE))
        ;
      g_usleep (5000);
    }
}

static void
wait_done (Monitor *m)
{
  while (m->busy || m->target >= 0)
    g_main_context_iteration (NULL, TRUE);
}

/* ---------- fakes ---------- */

/* An EDID that only holds a name and a serial number. */
static GBytes *
make_edid (const gchar *name, guchar serial)
{
  guchar raw[EDID_SIZE] = { 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00 };
  guchar *d = raw + 72;

  raw[12] = serial;
  raw[54] = 1;           /* the first descriptor is a video mode, not a text */
  d[3] = 0xfc;
  memset (d + 5, ' ', 13);
  memcpy (d + 5, name, strlen (name));
  d[5 + strlen (name)] = '\n';
  return g_bytes_new (raw, sizeof raw);
}

/* A connector in the fake /sys. ddc: where its link points, or NULL. inside: a bus that is a
 * directory in the connector, or -1. */
static void
make_connector (const gchar *name, GBytes *edid, const gchar *status, const gchar *ddc, gint inside)
{
  g_autofree gchar *path = g_build_filename (dir, "sys", name, NULL);
  g_autofree gchar *edid_file = g_build_filename (path, "edid", NULL);
  g_autofree gchar *status_file = g_build_filename (path, "status", NULL);
  g_autofree gchar *link = g_build_filename (path, "ddc", NULL);
  g_autofree gchar *sub = g_strdup_printf ("%s/i2c-%d", path, inside);

  g_mkdir_with_parents (path, 0755);
  if (edid != NULL)
    g_file_set_contents (edid_file, g_bytes_get_data (edid, NULL), g_bytes_get_size (edid), NULL);
  g_file_set_contents (status_file, status, -1, NULL);
  if (ddc != NULL && symlink (ddc, link) != 0)
    g_error ("symlink %s", link);
  if (inside >= 0)
    g_mkdir (sub, 0755);
}

/* The value that the fake ddcutil holds for a bus or an EDID. */
static gint
stored (const gchar *key)
{
  g_autofree gchar *name = g_strdup_printf ("bus%.40s", key), *file = g_build_filename (dir, name, NULL), *text = NULL;
  return g_file_get_contents (file, &text, NULL, NULL) ? atoi (text) : -1;
}

/* Number of calls of the fake ddcutil that hold this text. */
static gint
calls (const gchar *text)
{
  g_autofree gchar *file = g_build_filename (dir, "log", NULL), *log = NULL;
  gint n = 0;

  if (!g_file_get_contents (file, &log, NULL, NULL))
    return 0;
  for (const gchar *s = strstr (log, text); s != NULL; s = strstr (s + 1, text))
    n++;
  return n;
}

static void
changed (Monitor *m, gpointer data)
{
  changes++;
}

static gint
fake_clock (void)
{
  return minute;
}

/* ---------- tests ---------- */

static void
test_edid (void)
{
  g_autoptr (GBytes) a = make_edid ("LEFT ONE", 1), b = make_edid ("LEFT ONE", 2), tiny = g_bytes_new ("abc", 3);
  g_autofree gchar *model = edid_model (a), *hex = edid_hex (a);

  check ("the name of the monitor is read from the EDID", g_strcmp0 (model, "LEFT ONE") == 0);
  check ("the EDID goes to ddcutil as 256 hex digits", hex != NULL && strlen (hex) == 256 && g_str_has_prefix (hex, "00ffffffffffff00"));
  check ("two monitors of one model are told apart by the serial number", edid_same (a, a) && !edid_same (a, b));
  check ("no EDID, or less than a block, is no monitor", edid_model (NULL) == NULL && edid_hex (tiny) == NULL
         && !edid_same (NULL, NULL) && !edid_same (tiny, tiny));
}

static void
test_connector (GBytes *left, GBytes *right, GBytes *other)
{
  g_autofree gchar *sys = g_build_filename (dir, "sys", NULL);
  g_autoptr (GBytes) unknown = make_edid ("NOT HERE", 9);

  check ("modesetting names: HDMI-1 is HDMI-A-1", connector_find_bus (sys, "HDMI-1", left) == 6);
  check ("a bus that is a directory in the connector", connector_find_bus (sys, "DP-1", right) == 11);
  check ("another driver's names: found by the EDID", connector_find_bus (sys, "DisplayPort-0", right) == 11
         && connector_find_bus (sys, "HDMI-0", left) == 6);
  check ("the same name on two cards: the EDID picks the card", connector_find_bus (sys, "HDMI-1", other) == 3);
  check ("no EDID: the name, and the card that has a monitor", connector_find_bus (sys, "HDMI-1", NULL) == 6
         && connector_find_bus (sys, "DP-2", NULL) == 8);
  check ("a monitor that the kernel does not show has no bus", connector_find_bus (sys, "DP-7", unknown) == -1
         && connector_find_bus (sys, "VGA-1", NULL) == -1);
  check ("no /sys/class/drm at all", connector_find_bus ("/nonexistent", "HDMI-1", left) == -1);
}

static void
test_brightness (GBytes *left, GBytes *right)
{
  g_autofree gchar *sys = g_build_filename (dir, "sys", NULL);
  g_autoptr (GBytes) hidden = make_edid ("HIDDEN", 5);
  g_autofree gchar *hidden_hex = edid_hex (hidden), *fail = g_build_filename (dir, "fail", NULL);
  GList *outputs = g_list_append (g_list_append (NULL, fake_output ("DP-1", 1920, right)), fake_output ("HDMI-1", 0, left));
  GList *list = monitors_update (NULL, outputs, sys, changed, NULL), *last;
  Monitor *m1 = list->data, *m2 = list->next->data, *m3;
  gint before;

  check ("the monitors are in order from left to right", g_list_length (list) == 2
         && !strcmp (m1->output, "HDMI-1") && !strcmp (m2->output, "DP-1"));
  check ("each has its bus and its name", m1->bus == 6 && m2->bus == 11
         && !g_strcmp0 (m1->model, "LEFT ONE") && !g_strcmp0 (m2->model, "RIGHT ONE"));

  check ("nothing is known before the first answer", monitor_level (m1) == -1);
  monitor_read (m1);
  monitor_read (m2);
  wait_done (m1);
  wait_done (m2);
  check ("reading gives the values of the monitors", m1->value == 70 && m2->value == 40 && changes == 2);

  for (gint v = 69; v >= 25; v--)       /* a drag */
    monitor_set (m1, v);
  check ("the level to show is the wanted one at once", monitor_level (m1) == 25);
  wait_done (m1);
  check ("a drag writes the first and the last value only", stored ("6") == 25 && m1->value == 25
         && calls ("--bus 6 --noverify setvcp") == 2 && stored ("11") == 40);

  /* The screen changes while a command runs and another value waits. */
  monitor_set (m1, 40);
  monitor_set (m1, 45);
  before = calls ("--bus 6");
  ((Output *) outputs->data)->x = -1920;      /* DP-1 moves to the left */
  list = monitors_update (list, outputs, sys, changed, NULL);
  check ("a monitor that is still there stays the same one", g_list_find (list, m1) != NULL && g_list_find (list, m2) != NULL);
  check ("and the list follows the new places", list->data == m2 && list->next->data == m1);
  monitor_read (m1);                           /* what the plugin does after a change */
  check ("its running command is not joined by a second one", m1->busy && calls ("--bus 6") == before);
  wait_done (m1);
  check ("and the value that waited is still written", stored ("6") == 45 && m1->value == 45
         && calls ("--bus 6 --terse getvcp") == 1);

  /* A monitor is unplugged while its command runs. */
  monitor_set (m1, 50);
  last = g_list_last (outputs);               /* HDMI-1 */
  outputs = g_list_remove_link (outputs, last);
  display_outputs_free (last);
  list = monitors_update (list, outputs, sys, changed, NULL);
  before = changes;
  wait_ms (600);
  check ("a removed monitor says nothing any more", g_list_length (list) == 1 && list->data == m2 && changes == before);

  /* A monitor that the kernel does not show, as with a driver that keeps its own buses. */
  outputs = g_list_append (outputs, fake_output ("DP-7", 0, hidden));
  list = monitors_update (list, outputs, sys, changed, NULL);
  m3 = g_list_last (list)->data;
  monitor_read (m3);
  wait_done (m3);
  check ("without a bus, ddcutil gets the EDID to find the monitor", m3->bus == -1 && m3->value == 70 && calls ("--edid 00ffffffffffff00") == 1);
  monitor_set (m3, 30);
  wait_done (m3);
  check ("and writes go the same way", stored (hidden_hex) == 30);

  outputs = g_list_append (outputs, fake_output ("VGA-1", 5000, NULL));
  list = monitors_update (list, outputs, sys, changed, NULL);
  m3 = g_list_last (list)->data;
  monitor_read (m3);
  check ("no bus and no EDID: an error, and no command", m3->error != NULL && !m3->busy && m3->value == -1);

  g_file_set_contents (fail, "", 0, NULL);
  monitor_set (m2, 90);
  wait_done (m2);
  check ("a monitor that does not answer: an error, the old value stays", m2->error != NULL && m2->value == 40 && monitor_level (m2) == 40);
  g_unlink (fail);
  monitor_read (m2);
  wait_done (m2);
  check ("the error goes away with the next answer", m2->error == NULL && m2->value == 40);

  monitors_free (list);
  display_outputs_free (outputs);
  wait_ms (300);
}

static void
test_night (void)
{
  Night n = { 0 };
  gdouble rgb[3], warm[3];

  check ("18:00 to 06:00 goes over midnight", !night_in_schedule (1079, 1080, 360) && night_in_schedule (1080, 1080, 360)
         && night_in_schedule (0, 1080, 360) && night_in_schedule (359, 1080, 360) && !night_in_schedule (360, 1080, 360));
  check ("08:00 to 10:00", !night_in_schedule (479, 480, 600) && night_in_schedule (480, 480, 600) && !night_in_schedule (600, 480, 600));
  check ("same start and end is the whole day", night_in_schedule (0, 480, 480) && night_in_schedule (480, 480, 480));

  night_tint (NIGHT_NEUTRAL_K, rgb);
  night_tint (3000, warm);
  check ("6500 K changes no colour", rgb[0] == 1 && rgb[1] == 1 && rgb[2] == 1);
  check ("a warm colour keeps red and takes away blue most", warm[0] == 1 && warm[1] < 1 && warm[2] < warm[1] && warm[2] > 0);

  night_init (&n, NULL, NULL, NULL);
  n.clock = fake_clock;
  n.temp = 3500;
  n.on = TRUE;
  minute = 17 * 60 + 59;
  night_apply (&n, FALSE);
  check ("before the start the screen is not touched", fake_writes == 0 && n.target_k == NIGHT_NEUTRAL_K);
  minute = 18 * 60;
  night_apply (&n, FALSE);
  check ("at the start the colour is set", fake_writes == 1 && n.applied_k == 3500 && fake_rgb[2] < 0.7);
  night_apply (&n, FALSE);
  check ("and set again later, in case the screen forgot it", fake_writes == 2);
  n.on = FALSE;
  night_apply (&n, FALSE);
  check ("switching off gives the colours back", fake_writes == 3 && fake_rgb[0] == 1 && fake_rgb[1] == 1 && fake_rgb[2] == 1);
  night_apply (&n, FALSE);
  check ("and then the screen is left alone", fake_writes == 3);

  n.preview = TRUE;
  night_apply (&n, FALSE);
  check ("a preview shows the colour while the switch is off", n.applied_k == 3500);
  n.preview = FALSE;
  night_apply (&n, FALSE);

  n.on = TRUE;
  night_apply (&n, TRUE);
  check ("a fade starts from the colour that is there", n.fade_id != 0 && n.target_k == 3500 && n.applied_k == NIGHT_NEUTRAL_K);
  wait_ms (NIGHT_FADE_MS / 10);
  check ("and moves on by itself", n.applied_k < NIGHT_NEUTRAL_K && n.applied_k > 3500);
  night_stop (&n);
  check ("stopping ends the fade and gives the colours back", n.fade_id == 0 && fake_rgb[2] == 1);
}

int
main (int argc, char **argv)
{
  g_autofree gchar *self = g_canonicalize_filename (argv[0], NULL), *here = g_path_get_dirname (self);
  g_autofree gchar *tool = g_build_filename (here, "fake-ddcutil", NULL);
  g_autofree gchar *bus11 = NULL;
  g_autoptr (GBytes) left = make_edid ("LEFT ONE", 1), right = make_edid ("RIGHT ONE", 2), other = make_edid ("OTHER CARD", 3);

  dir = g_dir_make_tmp ("brightness-test-XXXXXX", NULL);
  g_setenv ("BRIGHTNESS_DDCUTIL", tool, TRUE);
  g_setenv ("FAKE_DIR", dir, TRUE);
  bus11 = g_build_filename (dir, "bus11", NULL);
  g_file_set_contents (bus11, "40\n", -1, NULL);

  make_connector ("card0-HDMI-A-1", left, "connected\n", "../../../i2c-6", -1);
  make_connector ("card0-DP-1", right, "connected\n", NULL, 11);
  make_connector ("card0-DP-2", NULL, "disconnected\n", "../../../i2c-7", -1);
  make_connector ("card1-HDMI-A-1", other, "connected\n", "../../../i2c-3", -1);
  make_connector ("card1-DP-2", NULL, "connected\n", "../../../i2c-8", -1);

  test_edid ();
  test_connector (left, right, other);
  test_brightness (left, right);
  test_night ();

  g_print ("%d failed\n", failed);
  if (failed == 0)
    {
      g_autofree gchar *cmd = g_strdup_printf ("rm -rf '%s'", dir);
      if (system (cmd) != 0)
        g_printerr ("could not remove %s\n", dir);
    }
  else
    g_print ("the files of this run are in %s\n", dir);
  return failed != 0;
}
