#include <math.h>

#include "display.h"
#include "night.h"

#define FADE_STEP_MS 50

/* Blackbody colour, Tanner Helland's approximation, 0..1 per channel. */
static void
kelvin_rgb (gdouble k, gdouble rgb[3])
{
  gdouble t = k / 100.0;
  rgb[0] = t <= 66 ? 255 : 329.698727446 * pow (t - 60, -0.1332047592);
  rgb[1] = t <= 66 ? 99.4708025861 * log (t) - 161.1195681661 : 288.1221695283 * pow (t - 60, -0.0755148492);
  rgb[2] = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231 * log (t - 10) - 305.0447927307;
  for (gint i = 0; i < 3; i++)
    rgb[i] = CLAMP (rgb[i], 0, 255) / 255.0;
}

void
night_tint (gint kelvin, gdouble rgb[3])
{
  gdouble ref[3];

  kelvin_rgb (kelvin, rgb);
  kelvin_rgb (NIGHT_NEUTRAL_K, ref);   /* so that 6500 K changes nothing */
  for (gint i = 0; i < 3; i++)
    rgb[i] = MIN (rgb[i] / ref[i], 1);
}

gboolean
night_in_schedule (gint now, gint from, gint to)
{
  gint len = (to - from + 1440) % 1440;
  gint pos = (now - from + 1440) % 1440;
  return len == 0 || pos < len;   /* same start and end: the whole day */
}

static gint
now_minutes (void)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  return g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now);
}

void
night_init (Night *n, GdkScreen *screen, void (*changed) (gpointer data), gpointer data)
{
  n->screen = screen;
  n->changed = changed;
  n->data = data;
  n->clock = now_minutes;
  n->target_k = n->applied_k = NIGHT_NEUTRAL_K;
  n->sched = TRUE;
  n->temp = 4500;
  n->from_min = 18 * 60;
  n->to_min = 6 * 60;
}

/* While active, set it again on every call: a mode change resets the gamma.
 * While neutral, set it only once, to leave other gamma tools alone. */
static void
colour_set (Night *n, gint k)
{
  gdouble rgb[3];

  if (k != NIGHT_NEUTRAL_K || n->applied_k != NIGHT_NEUTRAL_K)
    {
      night_tint (k, rgb);
      display_set_tint (n->screen, rgb);
    }
  n->applied_k = k;
}

static void
fade_stop (Night *n)
{
  if (n->fade_id != 0)
    g_source_remove (n->fade_id);
  n->fade_id = 0;
}

static gboolean
fade_step (gpointer data)
{
  Night *n = data;
  gdouble f = MIN ((g_get_monotonic_time () - n->fade_start) / (NIGHT_FADE_MS * 1000.0), 1);

  colour_set (n, n->fade_from + (gint) lround (f * (n->target_k - n->fade_from)));
  if (f < 1)
    return G_SOURCE_CONTINUE;
  n->fade_id = 0;
  return G_SOURCE_REMOVE;
}

void
night_apply (Night *n, gboolean fade)
{
  gboolean on = n->on && (!n->sched || night_in_schedule (n->clock (), n->from_min, n->to_min));
  gint k = on || n->preview ? n->temp : NIGHT_NEUTRAL_K;

  /* A fade that already goes to this colour can go on. */
  if (n->fade_id == 0 || k != n->target_k)
    {
      fade_stop (n);
      if (fade && k != n->applied_k)
        {
          n->fade_from = n->applied_k;
          n->fade_start = g_get_monotonic_time ();
          n->fade_id = g_timeout_add (FADE_STEP_MS, fade_step, n);
        }
      else
        colour_set (n, k);
    }
  n->target_k = k;
  if (n->changed != NULL)
    n->changed (n->data);
}

void
night_stop (Night *n)
{
  fade_stop (n);
  colour_set (n, NIGHT_NEUTRAL_K);
}
