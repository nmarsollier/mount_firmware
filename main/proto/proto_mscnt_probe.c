/* Proto — proto_mscnt_probe.c
 *
 * TEMPORARY — MSCNT validation probe (see docs/ref02_mscnt_validation.md).
 *
 * Exposes a `probe_mscnt` action (read MSCNT + INTPOL, set MRES through the
 * production path, move one STEP pulse) for physical validation on Monturita.
 * Every UART read is checked: a failed read aborts the experiment rather than
 * becoming a bogus zero MSCNT.  Compiled empty when CONFIG_MSCNT_PROBE is off;
 * removed once the conservation strategy is decided.
 */

#include "proto_internal.h"

#include <stdio.h>
#include <string.h>

#include "tmc.h"

#ifdef CONFIG_MSCNT_PROBE

static void emit_error(char *out, size_t cap, uint32_t id, const char *err) {
    snprintf(out, cap, "{\"type\":\"action\",\"id\":%lu,\"ok\":false,\"error\":\"%s\"}",
             (unsigned long) id, err);
}

/* Read MSCNT of both axes; false (and leaves *out untouched) on any UART failure. */
static bool read_mscnt_pair(uint32_t *ra, uint32_t *dec) {
    return tmc2209_get_mscnt(AXIS_RA, ra) == ESP_OK
        && tmc2209_get_mscnt(AXIS_DEC, dec) == ESP_OK;
}

static int probe_axis_parse(const char *value) {
    if (strcmp(value, "ra") == 0) return AXIS_RA;
    if (strcmp(value, "dec") == 0) return AXIS_DEC;
    return -1;
}

/* op "read": verified mres, effective INTPOL, MSCNT and canonical positions. */
static void probe_read(const char *req, uint32_t id, char *out, size_t cap) {
    (void) req;
    uint32_t ra_mscnt = 0, dec_mscnt = 0;
    bool ra_intpol = false, dec_intpol = false;
    if (!read_mscnt_pair(&ra_mscnt, &dec_mscnt)
        || tmc2209_get_intpol(AXIS_RA, &ra_intpol) != ESP_OK
        || tmc2209_get_intpol(AXIS_DEC, &dec_intpol) != ESP_OK) {
        emit_error(out, cap, id, "mscnt/intpol read failed");
        return;
    }
    MotorsState s = motors_current_state();
    snprintf(out, cap,
             "{\"type\":\"action\",\"id\":%lu,\"ok\":true,\"mres\":%u,"
             "\"intpol_ra\":%s,\"intpol_dec\":%s,"
             "\"mscnt_ra\":%lu,\"mscnt_dec\":%lu,\"ra_steps\":%lld,\"dec_steps\":%lld}",
             (unsigned long) id, (unsigned) motors_microsteps_active(),
             ra_intpol ? "true" : "false", dec_intpol ? "true" : "false",
             (unsigned long) ra_mscnt, (unsigned long) dec_mscnt,
             (long long) s.ra_steps, (long long) s.dec_steps);
}

/* op "set_mres": MSCNT/INTPOL before, apply, verified mres, MSCNT/INTPOL after. */
static void probe_set_mres(const char *req, uint32_t id, char *out, size_t cap) {
    int mres = 0;
    if (!proto_json_get_int(req, "mres", &mres)) {
        emit_error(out, cap, id, "mres required");
        return;
    }
    /* Validate the value belongs to the allowed set (power of two in [2..128])
     * before narrowing to uint16_t. */
    if (mres < MOTORS_MIN_MICROSTEPS || mres > MOTORS_MAX_MICROSTEPS
        || (mres & (mres - 1)) != 0) {
        emit_error(out, cap, id, "mres out of allowed range");
        return;
    }

    uint32_t ra_before = 0, dec_before = 0;
    bool ra_intpol_before = false, dec_intpol_before = false;
    if (!read_mscnt_pair(&ra_before, &dec_before)
        || tmc2209_get_intpol(AXIS_RA, &ra_intpol_before) != ESP_OK
        || tmc2209_get_intpol(AXIS_DEC, &dec_intpol_before) != ESP_OK) {
        emit_error(out, cap, id, "mscnt/intpol read failed before set");
        return;
    }

    if (!motors_mscnt_probe_set_mres((uint16_t) mres)) {
        emit_error(out, cap, id, "set_mres failed (unverified or hardware fault)");
        return;
    }

    uint32_t ra_after = 0, dec_after = 0;
    bool ra_intpol_after = false, dec_intpol_after = false;
    if (!read_mscnt_pair(&ra_after, &dec_after)
        || tmc2209_get_intpol(AXIS_RA, &ra_intpol_after) != ESP_OK
        || tmc2209_get_intpol(AXIS_DEC, &dec_intpol_after) != ESP_OK) {
        emit_error(out, cap, id, "mscnt/intpol read failed after set");
        return;
    }

    snprintf(out, cap,
             "{\"type\":\"action\",\"id\":%lu,\"ok\":true,\"mres\":%u,"
             "\"intpol_ra\":%s,\"intpol_dec\":%s,"
             "\"mscnt_ra_before\":%lu,\"mscnt_ra_after\":%lu,"
             "\"mscnt_dec_before\":%lu,\"mscnt_dec_after\":%lu}",
             (unsigned long) id, (unsigned) motors_microsteps_active(),
             ra_intpol_after ? "true" : "false", dec_intpol_after ? "true" : "false",
             (unsigned long) ra_before, (unsigned long) ra_after,
             (unsigned long) dec_before, (unsigned long) dec_after);
}

/* op "step": move one pulse (with safety + verification), then read MSCNT/pos. */
static void probe_step(const char *req, uint32_t id, char *out, size_t cap) {
    char axis[8];
    int dir = 1;
    if (!proto_json_get_string(req, "axis", axis, sizeof(axis))) {
        emit_error(out, cap, id, "axis required");
        return;
    }
    proto_json_get_int(req, "dir", &dir);
    int a = probe_axis_parse(axis);
    if (a < 0) {
        emit_error(out, cap, id, "axis must be ra or dec");
        return;
    }

    MotorResultCode rc = motors_mscnt_probe_step(a, dir);
    if (rc == MOTOR_ERR_INVALID_AXIS) {
        emit_error(out, cap, id, "dir must be +1 or -1");
        return;
    }
    if (rc == MOTOR_ERR_BUSY) {
        emit_error(out, cap, id, "mount not ready for probe (motion active)");
        return;
    }
    if (rc != MOTOR_OK) {
        emit_error(out, cap, id, "probe step failed (limits/hardware)");
        return;
    }

    uint32_t ra_mscnt = 0, dec_mscnt = 0;
    if (!read_mscnt_pair(&ra_mscnt, &dec_mscnt)) {
        emit_error(out, cap, id, "mscnt read failed after step");
        return;
    }
    MotorsState s = motors_current_state();
    snprintf(out, cap,
             "{\"type\":\"action\",\"id\":%lu,\"ok\":true,\"mres\":%u,"
             "\"mscnt_ra\":%lu,\"mscnt_dec\":%lu,\"ra_steps\":%lld,\"dec_steps\":%lld}",
             (unsigned long) id, (unsigned) motors_microsteps_active(),
             (unsigned long) ra_mscnt, (unsigned long) dec_mscnt,
             (long long) s.ra_steps, (long long) s.dec_steps);
}

void proto_mscnt_probe_handle(const char *req, uint32_t id, char *out, size_t cap) {
    char op[16];
    if (!proto_json_get_string(req, "op", op, sizeof(op))) {
        emit_error(out, cap, id, "op required");
        return;
    }
    if (strcmp(op, "read") == 0) {
        probe_read(req, id, out, cap);
    } else if (strcmp(op, "set_mres") == 0) {
        probe_set_mres(req, id, out, cap);
    } else if (strcmp(op, "step") == 0) {
        probe_step(req, id, out, cap);
    } else {
        emit_error(out, cap, id, "unknown op");
    }
}

#endif
