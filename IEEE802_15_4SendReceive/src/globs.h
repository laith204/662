/* Board identities populated by main.c at startup.
 * The UID identifies the device; the session identifies its current boot.
 */

#ifndef GLOBS_H
#define GLOBS_H

#include <stdint.h>

/* Radio and timing settings are separate, in app_config.h. */
extern uint64_t device_uid;
extern uint32_t boot_session;

#endif
