/* Motors - motors_emitted_pulses.c
 *
 * PCNT01 diagnostic accessor: the generator's cumulative emitted-pulse counter
 * (counter A), exposed through the public motors API so the step-check module can
 * read it without touching the generator's internal state.
 */

#include "motors_internal.h"

void motors_emitted_pulses(uint32_t *ra_out, uint32_t *dec_out) {
    gen_hw_emitted_pulses(ra_out, dec_out);
}
