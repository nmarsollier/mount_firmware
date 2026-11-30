/* Mount - mount_get_lst.c
 *
 * Local Sidereal Time and the fractional wall-clock instant for the configured
 * site. LST anchors RA, HA and the meridian logic used by go-to and status.
 */
#include "mount.h"
#include "mount_internal.h"

#include <sys/time.h>

#include "geometry/mount_geometry.h"

/* Current unix instant with sub-second precision.
 * Fractional seconds avoid the ~15"/s sawtooth in reported RA. */
double mount_unix_now(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double) tv.tv_sec + (double) tv.tv_usec / 1e6;
}

/* Local Sidereal Time, in hours, for the configured site right now. */
float mount_get_lst(void) {
    return geometry_lst(mount_internal_state.lon, mount_unix_now());
}
