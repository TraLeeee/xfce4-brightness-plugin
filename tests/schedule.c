/* Test the night light schedule in the popup with a fake clock. No window is shown, no setting
 * is saved, and the screen colours do not change: tests/fake-display.c is the screen. */
#include "fake-display.h"
#include "plugin.h"

static gint minute;      /* the fake time of day */

static gint
fake_clock (void)
{
  return minute;
}

#define blue fake_rgb[2]         /* blue at full white, 0..1 */
#define writes fake_writes       /* number of gamma writes */

static gint failed;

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
      while (gtk_events_pending ())
        gtk_main_iteration ();
      g_usleep (5000);
    }
}

/* What the plugin does every half minute. */
static void
tick (Plugin *p)
{
  night_apply (&p->night, TRUE);
}

static void
at (Plugin *p, gint hour, gint min)
{
  minute = hour * 60 + min;
  tick (p);
}

static void
night_changed (gpointer data)
{
  popup_night_changed (data);
}

static gboolean
label_is (Plugin *p, const gchar *text)
{
  return g_strcmp0 (gtk_label_get_text (GTK_LABEL (p->night_info)), text) == 0;
}

int
main (int argc, char **argv)
{
  gtk_init (&argc, &argv);

  Plugin *p = g_new0 (Plugin, 1);        /* conf stays NULL, so nothing is saved */
  p->screen = gdk_screen_get_default ();
  p->button = gtk_toggle_button_new ();
  p->icon = gtk_image_new ();
  night_init (&p->night, p->screen, night_changed, p);
  p->night.clock = fake_clock;
  p->night.temp = 3500;
  minute = 17 * 60 + 59;
  popup_build (p);
  gtk_switch_set_active (GTK_SWITCH (p->night_switch), TRUE);
  check ("before the start: waiting, screen not touched", label_is (p, "Starts at 18:00") && writes == 0);

  at (p, 18, 0);
  check ("at the start the label shows the slider value at once", label_is (p, "On, 3500 K"));
  wait_ms (NIGHT_FADE_MS / 2);
  gdouble half = blue;
  check ("halfway the fade the colour is in between", p->night.applied_k > 4500 && p->night.applied_k < 5500);
  tick (p);
  g_signal_emit_by_name (p->window, "hide");
  check ("a tick or closing the popup does not cut the fade short", p->night.fade_id != 0 && blue >= half - 0.05);
  wait_ms (NIGHT_FADE_MS / 2 + 300);
  g_print ("blue: halfway %.3f, end %.3f\n", half, blue);
  check ("the full colour is there after the fade", p->night.fade_id == 0 && p->night.applied_k == 3500 && blue < half);

  GtkToggleButton *hours = GTK_TOGGLE_BUTTON (p->sched_check);
  gtk_toggle_button_set_active (hours, FALSE);
  gboolean same = label_is (p, "On, 3500 K") && p->night.applied_k == 3500;
  gtk_toggle_button_set_active (hours, TRUE);
  check ("the checkbox changes nothing during the set hours", same && label_is (p, "On, 3500 K") && p->night.applied_k == 3500);

  at (p, 5, 59);
  check ("full colour until the last minute", p->night.applied_k == 3500 && p->night.fade_id == 0);
  at (p, 6, 0);
  check ("at the end the fade starts", label_is (p, "Starts at 18:00") && p->night.fade_id != 0);
  wait_ms (NIGHT_FADE_MS + 300);
  check ("the normal colours are back after the fade", p->night.fade_id == 0 && p->night.applied_k == NIGHT_NEUTRAL_K && blue == 1);
  gint count = writes;
  tick (p);
  check ("and then the screen is left alone", writes == count);

  gtk_toggle_button_set_active (hours, FALSE);
  check ("changes by hand are immediate", p->night.fade_id == 0 && p->night.applied_k == 3500);
  gtk_toggle_button_set_active (hours, TRUE);
  check ("in both directions", p->night.fade_id == 0 && p->night.applied_k == NIGHT_NEUTRAL_K);

  at (p, 18, 0);
  wait_ms (NIGHT_FADE_MS / 3);
  gtk_switch_set_active (GTK_SWITCH (p->night_switch), FALSE);
  check ("switching off during the fade restores the colours at once", p->night.fade_id == 0 && blue == 1);
  wait_ms (300);
  check ("and it stays off", blue == 1 && label_is (p, "Off"));

  g_print ("%d failed\n", failed);
  return failed != 0;
}
