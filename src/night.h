/* Night light: which colour temperature the screen should have now, and the fade to it.
 * No widgets in here. The colour itself goes to the screen through display.h. */

#ifndef NIGHT_H
#define NIGHT_H

#include <gdk/gdk.h>

#define NIGHT_NEUTRAL_K 6500     /* changes nothing */
#define NIGHT_MIN_K 2500
#define NIGHT_MAX_K 6000
#define NIGHT_FADE_MS 4500       /* colour change when the schedule starts or ends */

typedef struct {
  /* Settings. Change them, then call night_apply(). */
  gboolean on;           /* the switch */
  gboolean sched;        /* only from from_min to to_min */
  gint temp;             /* kelvin */
  gint from_min, to_min; /* minutes after midnight */
  gboolean preview;      /* show temp now, whatever the switch says */

  /* State, read only. */
  gint target_k;         /* wanted temperature, this is the one to show to the user */
  gint applied_k;        /* on the screen now, differs from target_k during a fade */
  guint fade_id;         /* not 0 during a fade */

  /* Private. */
  GdkScreen *screen;
  gint fade_from;        /* temperature at the start of the fade */
  gint64 fade_start;
  gint (*clock) (void);  /* minutes after midnight now; a test puts its own clock here */
  void (*changed) (gpointer data);
  gpointer data;
} Night;

/* changed is called after every night_apply(), to show the new state. */
void night_init (Night *n, GdkScreen *screen, void (*changed) (gpointer data), gpointer data);

/* Work out the temperature for now and put it on the screen.
 * fade: change the colour slowly. Only for changes that the user did not make just now. */
void night_apply (Night *n, gboolean fade);

/* Stop for good, and give the screen its own colours back. */
void night_stop (Night *n);

/* TRUE if minute now of the day is in a schedule, which may go over midnight. */
gboolean night_in_schedule (gint now, gint from, gint to);

/* The tint for a temperature: what to multiply red, green and blue by. All 1 at NEUTRAL_K. */
void night_tint (gint kelvin, gdouble rgb[3]);

#endif
