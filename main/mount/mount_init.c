/* Mount - mount_init.c
 *
 * Startup entry point for the mount module: owns the active site settings and
 * loads them so the mount is ready for go-to, tracking and park/unpark.
 */
#include "mount.h"
#include "mount_internal.h"

MountSettings mount_internal_state;

/* Load persisted site configuration; no physical motion. */
void mount_init(void) {
    mount_settings_load(&mount_internal_state);
}
