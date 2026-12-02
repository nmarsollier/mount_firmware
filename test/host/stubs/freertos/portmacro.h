#pragma once
/* Minimal FreeRTOS portmacro stand-in for host-side tests.  The ISR critical
 * section macros map to the same pthread mutex as the task-context ones — the
 * generator's "ISR" runs in a host pthread. */

#include "FreeRTOS.h"

#define portENTER_CRITICAL_ISR(m) pthread_mutex_lock(&(m)->mtx)
#define portEXIT_CRITICAL_ISR(m)  pthread_mutex_unlock(&(m)->mtx)
