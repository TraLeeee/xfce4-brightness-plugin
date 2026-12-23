/* The X11 side of display.h: outputs and gamma ramps through XRandR. */

#include <math.h>
#include <string.h>
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>

#include "display.h"

gboolean
display_supported (GdkDisplay *display)
{
  return GDK_IS_X11_DISPLAY (display);
}

/* ---------- outputs ---------- */

static GBytes *
output_edid (Display *dpy, RROutput output)
{
  Atom name = XInternAtom (dpy, "EDID", True), type = None;
  int format = 0;
  unsigned long n = 0, after = 0;
  unsigned char *data = NULL;
  GBytes *edid = NULL;

  if (name == None)
    return NULL;
  if (XRRGetOutputProperty (dpy, output, name, 0, 256, False, False, AnyPropertyType,
                            &type, &format, &n, &after, &data) == Success
      && type == XA_INTEGER && format == 8 && n > 0)
    edid = g_bytes_new (data, n);
  if (data != NULL)
    XFree (data);
  return edid;
}

GList *
display_outputs (GdkScreen *screen)
{
  GdkDisplay *display = gdk_screen_get_display (screen);
  Display *dpy = GDK_SCREEN_XDISPLAY (screen);
  XRRScreenResources *res;
  GList *list = NULL;

  gdk_x11_display_error_trap_push (display);
  res = XRRGetScreenResourcesCurrent (dpy, GDK_WINDOW_XID (gdk_screen_get_root_window (screen)));
  for (gint i = 0; res != NULL && i < res->noutput; i++)
    {
      XRROutputInfo *out = XRRGetOutputInfo (dpy, res, res->outputs[i]);
      if (out == NULL)
        continue;
      if (out->connection == RR_Connected && out->crtc != None)
        {
          XRRCrtcInfo *crtc = XRRGetCrtcInfo (dpy, res, out->crtc);
          Output *o = g_new0 (Output, 1);
          o->name = g_strndup (out->name, out->nameLen);
          o->x = crtc != NULL ? crtc->x : 0;
          o->edid = output_edid (dpy, res->outputs[i]);
          if (crtc != NULL)
            XRRFreeCrtcInfo (crtc);
          list = g_list_append (list, o);
        }
      XRRFreeOutputInfo (out);
    }
  if (res != NULL)
    XRRFreeScreenResources (res);
  gdk_x11_display_error_trap_pop_ignored (display);
  return list;
}

static void
output_free (gpointer data)
{
  Output *o = data;
  g_free (o->name);
  g_clear_pointer (&o->edid, g_bytes_unref);
  g_free (o);
}

void
display_outputs_free (GList *outputs)
{
  g_list_free_full (outputs, output_free);
}

/* ---------- tint ----------
 * The ramp that was there before the tint can hold a colour calibration, so it is kept and
 * given back afterwards. It is kept in a property of the root window, one per CRTC: there it
 * outlives a crash of the plugin, and a second plugin on another panel finds the same one. */

static Atom
saved_atom (Display *dpy, RRCrtc crtc)
{
  g_autofree gchar *name = g_strdup_printf ("_XFCE4_BRIGHTNESS_PLUGIN_GAMMA_%lu", (gulong) crtc);
  return XInternAtom (dpy, name, False);
}

static XRRCrtcGamma *
saved_load (Display *dpy, Window root, RRCrtc crtc, gint size)
{
  Atom type = None;
  int format = 0;
  unsigned long n = 0, after = 0;
  unsigned char *data = NULL;
  XRRCrtcGamma *g = NULL;

  /* Three ramps of 16 bit values, and the length is asked for in units of 32 bit. */
  if (XGetWindowProperty (dpy, root, saved_atom (dpy, crtc), 0, (3 * size + 1) / 2, False, XA_CARDINAL,
                          &type, &format, &n, &after, &data) == Success
      && type == XA_CARDINAL && format == 16 && n == 3 * (unsigned long) size && after == 0)
    {
      const unsigned short *v = (const unsigned short *) data;
      g = XRRAllocGamma (size);
      if (g != NULL)
        {
          memcpy (g->red, v, size * sizeof *v);
          memcpy (g->green, v + size, size * sizeof *v);
          memcpy (g->blue, v + 2 * size, size * sizeof *v);
        }
    }
  if (data != NULL)
    XFree (data);
  return g;
}

static void
saved_store (Display *dpy, Window root, RRCrtc crtc, const XRRCrtcGamma *g)
{
  g_autofree unsigned short *v = g_new (unsigned short, 3 * g->size);

  memcpy (v, g->red, g->size * sizeof *v);
  memcpy (v + g->size, g->green, g->size * sizeof *v);
  memcpy (v + 2 * g->size, g->blue, g->size * sizeof *v);
  XChangeProperty (dpy, root, saved_atom (dpy, crtc), XA_CARDINAL, 16, PropModeReplace,
                   (const unsigned char *) v, 3 * g->size);
}

static void
crtc_tint (Display *dpy, Window root, RRCrtc crtc, const gdouble rgb[3])
{
  gboolean neutral = rgb[0] >= 1 && rgb[1] >= 1 && rgb[2] >= 1;
  gint size = XRRGetCrtcGammaSize (dpy, crtc);
  XRRCrtcGamma *base, *g;

  if (size < 2)
    return;
  base = saved_load (dpy, root, crtc, size);
  if (neutral)
    {
      /* Nothing kept: there is no tint of ours, so leave the ramp to other gamma tools. */
      if (base != NULL)
        {
          XRRSetCrtcGamma (dpy, crtc, base);
          XDeleteProperty (dpy, root, saved_atom (dpy, crtc));
          XRRFreeGamma (base);
        }
      return;
    }

  if (base == NULL)
    {
      base = XRRGetCrtcGamma (dpy, crtc);
      if (base == NULL || base->size != size)
        {
          if (base != NULL)
            XRRFreeGamma (base);
          return;
        }
      saved_store (dpy, root, crtc, base);
    }
  g = XRRAllocGamma (size);
  if (g != NULL)
    {
      for (gint j = 0; j < size; j++)
        {
          g->red[j] = lround (base->red[j] * MIN (rgb[0], 1));
          g->green[j] = lround (base->green[j] * MIN (rgb[1], 1));
          g->blue[j] = lround (base->blue[j] * MIN (rgb[2], 1));
        }
      XRRSetCrtcGamma (dpy, crtc, g);
      XRRFreeGamma (g);
    }
  XRRFreeGamma (base);
}

void
display_set_tint (GdkScreen *screen, const gdouble rgb[3])
{
  GdkDisplay *display = gdk_screen_get_display (screen);
  Display *dpy = GDK_SCREEN_XDISPLAY (screen);
  Window root = GDK_WINDOW_XID (gdk_screen_get_root_window (screen));
  XRRScreenResources *res;

  gdk_x11_display_error_trap_push (display);
  res = XRRGetScreenResourcesCurrent (dpy, root);
  for (gint i = 0; res != NULL && i < res->ncrtc; i++)
    crtc_tint (dpy, root, res->crtcs[i], rgb);
  if (res != NULL)
    XRRFreeScreenResources (res);
  XFlush (dpy);
  gdk_x11_display_error_trap_pop_ignored (display);
}
