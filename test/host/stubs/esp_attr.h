#pragma once

/* IRAM_ATTR is a no-op on the host — it marks functions that must be resident
 * in IRAM so the GPTimer ISR can call them while the FLASH cache is disabled. */
#define IRAM_ATTR
