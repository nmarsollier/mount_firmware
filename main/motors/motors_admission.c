/* Motors - motors_admission.c
 *
 * Admission control and the small shared motion state.  Producers call the
 * direct motion functions; this module owns the gate that keeps new motion out
 * while a STOP/PARK is in progress, plus the active-operation, tracking-restore
 * and MoveAxis-session state those functions share.
 */

#include "motors.h"
#include "motors_internal.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Admission gate — while a STOP/PARK is in progress no new motion is accepted. */
static volatile bool s_stopping = false;

portMUX_TYPE motors_admission_lock = portMUX_INITIALIZER_UNLOCKED;

/* A discrete operation is active, from publication to completion. */
volatile bool motors_active_op = false;

/* Tracking mode to restore when the active discrete operation completes. */
volatile TrackingMode motors_resume_tracking = TRACKING_NONE;

/* Pending SlewAndTrack tracking intent (D17), established atomically with operation
 * admission and consumed by the coordinator after successful positioning. */
volatile bool  motors_slew_and_track_pending = false;
volatile float motors_slew_and_track_ra_dps = 0.0f;
volatile float motors_slew_and_track_dec_dps = 0.0f;
volatile float motors_slew_and_track_max_dps = 0.0f;

/* Close admission and clear the transient motion state. */
static void admission_close_unlocked(void) {
    s_stopping = true;
    motors_active_op = false;
    motors_resume_tracking = TRACKING_NONE;
    motors_slew_and_track_pending = false;
    motors_slew_and_track_ra_dps = 0.0f;
    motors_slew_and_track_dec_dps = 0.0f;
    motors_slew_and_track_max_dps = 0.0f;
    motors_manual_move = false;
    motors_saved_tracking = TRACKING_NONE;
}

/* Close admission and drop the manual session (STOP entry). */
void motors_stop_begin(void) {
    portENTER_CRITICAL(&motors_admission_lock);
    admission_close_unlocked();
    portEXIT_CRITICAL(&motors_admission_lock);
}

/* Close admission unless a STOP already did. */
void motors_admission_close(void) {
    portENTER_CRITICAL(&motors_admission_lock);
    if (!s_stopping) {
        admission_close_unlocked();
    }
    portEXIT_CRITICAL(&motors_admission_lock);
}

/* Reopen admission unconditionally. */
void motors_admission_open_locked(void) {
    portENTER_CRITICAL(&motors_admission_lock);
    s_stopping = false;
    portEXIT_CRITICAL(&motors_admission_lock);
}

/* Reopen admission unless the motors are in ERROR. */
bool motors_admission_open(void) {
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return false;
    }
    motors_admission_open_locked();
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

/* Admit a new motion: the gate must be open and, when `exclusive`, no discrete
 * operation may be active; optionally mark a discrete operation active.  A
 * discrete operation (GOTO/HOME) also requires no active MoveAxis session, so a
 * GOTO cannot be admitted while a manual move is running. */
bool motors_motion_admit(bool exclusive, bool mark_active) {
    portENTER_CRITICAL(&motors_admission_lock);
    bool busy = motors_active_op || (mark_active && motors_manual_move);
    bool ok = !s_stopping && (!exclusive || !busy);
    if (ok && mark_active) {
        motors_active_op = true;
    }
    portEXIT_CRITICAL(&motors_admission_lock);
    return ok;
}

/* A PulseGuide is admitted only when no discrete operation and no MoveAxis
 * session is running, so it never changes the resolution mid-operation. */
bool motors_guide_admit(void) {
    portENTER_CRITICAL(&motors_admission_lock);
    bool ok = !s_stopping && !motors_active_op && !motors_manual_move;
    portEXIT_CRITICAL(&motors_admission_lock);
    return ok;
}

/* ── MoveAxis ────────────────────────────────────────────────────────────── */

/* Set the MoveAxis setpoint and mark the manual session open.  Opening and
 * updating a session share this one write (the session flag is idempotent), so
 * the joint and per-axis producers never keep two divergent copies. */
bool motors_manual_setpoint_under_lock(float ra_speed, float dec_speed) {
    if (s_stopping) {
        return false;
    }
    motors_manual_move = true;
    motors_move_axis_ra_dps = ra_speed;
    motors_move_axis_dec_dps = dec_speed;
    return true;
}

void motors_tracking_restore(TrackingMode mode) {
    /* Serialised against any new session admission, so the restore cannot be
     * overtaken by a concurrent session. */
    portENTER_CRITICAL(&motors_admission_lock);
    motors_resume_tracking = mode;
    portEXIT_CRITICAL(&motors_admission_lock);
    if (motors_motion_task_handle != NULL) {
        xTaskNotifyGive(motors_motion_task_handle);
    }
}
