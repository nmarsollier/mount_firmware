/* Mount - mount_get_visible_status_data.c
 *
 * Return the active site settings snapshot the protocol reads for CONFIG.
 */
#include "mount.h"
#include "mount_internal.h"

/* Return the active site settings snapshot. */
VisibleStatusData mount_get_visible_status(void) {
    return (VisibleStatusData){ .settings = mount_internal_state };
}
