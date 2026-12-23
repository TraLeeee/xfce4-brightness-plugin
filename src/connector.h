/* The kernel's side of an output: its connector in /sys/class/drm, which knows the I2C bus
 * that DDC/CI goes over. */

#ifndef CONNECTOR_H
#define CONNECTOR_H

#include <glib.h>

#define CONNECTOR_SYSFS "/sys/class/drm"

/* The I2C bus of the connector that an output of the display server is on, or -1.
 * sysfs is CONNECTOR_SYSFS, or a copy of it in a test. edid may be NULL. */
gint connector_find_bus (const gchar *sysfs, const gchar *output, GBytes *edid);

#endif
