/* Test the night light schedule with a fake clock. No window is shown, no setting is saved,
 * and the screen colours do not change. */
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/extensions/Xrandr.h>

static gint minute;      /* the fake time of day */
static gint writes;      /* number of gamma writes */
static gdouble blue;     /* blue at full white, 0..1 */

static GDateTime *
fake_now (void)
{
  return g_date_time_new_local (2026, 1, 1, minute / 60, minute % 60, 0);
}

static void
fake_gamma (XRRCrtcGamma *g)
{
  blue = g->blue[g->size - 1] / 65535.0;
  writes++;
}

#define g_date_time_new_now_local() fake_now ()
#define XRRSetCrtcGamma(dpy, crtc, g) fake_gamma (g)
#include "../brightness.c"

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

static void
at (Plugin *p, gint hour, gint min)
{
  minute = hour * 60 + min;
  tick (p);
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

  check ("18:00 to 06:00 goes over midnight", !in_schedule (1079, 1080, 360) && in_schedule (1080, 1080, 360)
         && in_schedule (0, 1080, 360) && in_schedule (359, 1080, 360) && !in_schedule (360, 1080, 360));
  check ("08:00 to 10:00", !in_schedule (479, 480, 600) && in_schedule (480, 480, 600) && !in_schedule (600, 480, 600));
  check ("same start and end is the whole day", in_schedule (0, 480, 480) && in_schedule (480, 480, 480));

  Plugin *p = g_new0 (Plugin, 1);        /* conf stays NULL, so nothing is saved */
  p->screen = gdk_screen_get_default ();
  p->button = gtk_toggle_button_new ();
  p->icon = gtk_image_new ();
  p->target_k = p->applied_k = NEUTRAL_K;
  p->sched = TRUE;
  p->temp = 3500;
  p->from_min = 18 * 60;
  p->to_min = 6 * 60;
  minute = 17 * 60 + 59;
  popup_build (p);
  gtk_switch_set_active (GTK_SWITCH (p->night_switch), TRUE);
  check ("before the start: waiting, screen not touched", label_is (p, "Starts at 18:00") && writes == 0);

  at (p, 18, 0);
  check ("at the start the label shows the slider value at once", label_is (p, "On, 3500 K"));
  wait_ms (FADE_MS / 2);
  gdouble half = blue;
  check ("halfway the fade the colour is in between", p->applied_k > 4500 && p->applied_k < 5500);
  tick (p);
  popup_hidden (p->window, p);
  check ("a tick or closing the popup does not cut the fade short", p->fade_id != 0 && blue >= half - 0.05);
  wait_ms (FADE_MS / 2 + 300);
  g_print ("blue: halfway %.3f, end %.3f\n", half, blue);
  check ("the full colour is there after the fade", p->fade_id == 0 && p->applied_k == 3500 && blue < half);

  GtkToggleButton *hours = GTK_TOGGLE_BUTTON (p->sched_check);
  gtk_toggle_button_set_active (hours, FALSE);
  gboolean same = label_is (p, "On, 3500 K") && p->applied_k == 3500;
  gtk_toggle_button_set_active (hours, TRUE);
  check ("the checkbox changes nothing during the set hours", same && label_is (p, "On, 3500 K") && p->applied_k == 3500);

  at (p, 5, 59);
  check ("full colour until the last minute", p->applied_k == 3500 && p->fade_id == 0);
  at (p, 6, 0);
  check ("at the end the fade starts", label_is (p, "Starts at 18:00") && p->fade_id != 0);
  wait_ms (FADE_MS + 300);
  check ("the normal colours are back after the fade", p->fade_id == 0 && p->applied_k == NEUTRAL_K && blue == 1);
  gint count = writes;
  tick (p);
  check ("and then the screen is left alone", writes == count);

  gtk_toggle_button_set_active (hours, FALSE);
  check ("changes by hand are immediate", p->fade_id == 0 && p->applied_k == 3500);
  gtk_toggle_button_set_active (hours, TRUE);
  check ("in both directions", p->fade_id == 0 && p->applied_k == NEUTRAL_K);

  at (p, 18, 0);
  wait_ms (FADE_MS / 3);
  gtk_switch_set_active (GTK_SWITCH (p->night_switch), FALSE);
  check ("switching off during the fade restores the colours at once", p->fade_id == 0 && blue == 1);
  wait_ms (300);
  check ("and it stays off", blue == 1 && label_is (p, "Off"));

  g_print ("%d failed\n", failed);
  return failed != 0;
}
