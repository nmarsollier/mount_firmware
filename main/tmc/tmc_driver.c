/* TMC — tmc_driver.c
 *
 * Purpose: full driver register configuration — the per-axis init sequence
 * (GCONF/IHOLD_IRUN/CHOPCONF/PWMCONF) plus the shared
 * configure-all-drivers entry used by both tmc2209_hw_init() and
 * tmc2209_reinit().  Also owns the active microstep resolution and chopper
 * mode state.
 */

#include "tmc.h"
#include "tmc_internal.h"
#include "profiles.h"

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "TMC_DRIVER";

/* Active microstep resolution on both drivers.  0 means "not yet configured":
 * tmc_configure_drivers() (via tmc2209_hw_init/reinit) sets it to the verified
 * profile resolution.  Only ever written after a verified read-back, so a
 * non-zero value is always the real hardware value — the motors layer trusts it
 * via tmc2209_get_microsteps(). */
uint16_t tmc_microsteps = 0;

/* Active chopper mode on both drivers.  Same trust rule as tmc_microsteps:
 * only ever written after a verified read-back. */
TmcChopMode tmc_chop_mode = TMC_CHOP_STEALTH;

/* Active hybrid threshold (TPWMTHRS) on both drivers.  0 = none.  TPWMTHRS is
 * write-only, so it is verified through the IFCNT acceptance mechanism, not a read-back. */
uint32_t tmc_hybrid_threshold = 0;

uint32_t tmc2209_get_hybrid_threshold(void) {
    return tmc_hybrid_threshold;
}

/* ── MRES conversion ───────────────────────────────────────── */

/* Convert a microstep count to the MRES register field.
 * TMC2209 MRES mapping: 256→0, 128→1, 64→2, 32→3, 16→4, 8→5, 4→6, 2→7, 1→8 */
bool tmc_microsteps_to_mres(uint16_t ms, uint8_t *mres) {
    switch (ms) {
        case 256: *mres = 0; return true;
        case 128: *mres = 1; return true;
        case 64:  *mres = 2; return true;
        case 32:  *mres = 3; return true;
        case 16:  *mres = 4; return true;
        case 8:   *mres = 5; return true;
        case 4:   *mres = 6; return true;
        case 2:   *mres = 7; return true;
        case 1:   *mres = 8; return true;
        default:  return false;
    }
}

/* Convert MRES register field back to microsteps — used for read-back verification. */
static bool tmc_mres_to_microsteps(uint8_t mres, uint16_t *microsteps) {
    switch (mres) {
        case 0:  *microsteps = 256; return true;
        case 1:  *microsteps = 128; return true;
        case 2:  *microsteps = 64;  return true;
        case 3:  *microsteps = 32;  return true;
        case 4:  *microsteps = 16;  return true;
        case 5:  *microsteps = 8;   return true;
        case 6:  *microsteps = 4;   return true;
        case 7:  *microsteps = 2;   return true;
        case 8:  *microsteps = 1;   return true;
        default: return false;
    }
}

/* ── Verified write helpers ─────────────────────────────────── */

/*
 * Write a register and verify the hardware latched it by reading it back.
 * Only the bits set in `mask` must match — reserved bits that the hardware
 * ignores are simply excluded. Retries on flaky single-wire UART reads.
 */
static esp_err_t tmc_write_verified(int axis, uint8_t reg,
                                    uint32_t value, uint32_t mask,
                                    uint32_t *readback)
{
    uint32_t rv = 0;
    for (int attempt = 0; attempt < 5; attempt++) {
        if (tmc_write_register(axis, reg, value) != ESP_OK) {
            return ESP_FAIL;
        }
        if (tmc_read_register(axis, reg, &rv) == ESP_OK
            && (rv & mask) == (value & mask)) {
            if (readback != NULL) *readback = rv;
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    if (readback != NULL) *readback = rv;
    return ESP_FAIL;
}

/*
 * Write a write-only register and verify the driver accepted it: IFCNT increments
 * on every valid write.  Write-only registers cannot be read back, so IFCNT is the
 * only available proof of acceptance.  Shared by IHOLD_IRUN (init) and TPWMTHRS
 * (hybrid chopper threshold).
 */
esp_err_t tmc_write_only_verified(int axis, uint8_t reg,
                                  uint32_t value)
{
    uint32_t before = 0, after = 0;
    for (int attempt = 0; attempt < 5; attempt++) {
        if (tmc_read_register(axis, TMC_REG_IFCNT, &before) == ESP_OK
            && tmc_write_register(axis, reg, value) == ESP_OK
            && tmc_read_register(axis, TMC_REG_IFCNT, &after) == ESP_OK
            && ((after - before) & 0xFFu) == 1u) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return ESP_FAIL;
}

/* ── SPREAD pin sense (shared with tmc_set_chop_mode.c) ───── */

/*
 * Read the SPREAD pin level (IOIN[8]).  Returns false when the read fails; the
 * caller then assumes SPREAD=LOW (spread_high stays false), matching the init
 * default below.
 */
bool tmc_read_spread_pin(int axis, bool *spread_high) {
    uint32_t ioin = 0;
    if (tmc_read_register(axis, TMC_REG_IOIN, &ioin) != ESP_OK) {
        return false;
    }
    *spread_high = (ioin & (1U << 8)) != 0;   /* IOIN[8] = SPREAD pin level */
    return true;
}

/* ── Driver init (write + verify) ──────────────────────────── */

static esp_err_t tmc_init_driver(int axis, uint16_t microsteps)
{
    esp_err_t result;
    uint32_t verify = 0;
    const AxisHardwareProfile *hw = &mount_profile.hardware.axes[axis];

    ESP_LOGI(TAG, "--- Initialising axis %s [UART %d, TX %d, RX %d] ---",
             tmc_axis_name(axis), hw->uart_num, hw->uart_tx_gpio, hw->uart_rx_gpio);

    /* ── GCONF: StealthChop base (chopper mode forced at runtime) ──
     * The SPREAD pin inverts en_SpreadCycle (spread_forzado = en_SpreadCycle
     * XOR SPREAD), so read its level from IOIN and set en_SpreadCycle (bit 2)
     * to the SAME value — this neutralises the inversion and keeps the base
     * mode StealthChop whatever the board's SPREAD wiring is.  TPWMTHRS is
     * explicitly reset to 0 (pure StealthChop) below.
     * mstep_reg_select (bit 7) = 1 takes microsteps from CHOPCONF.MRES;
     * pdn_disable (bit 6) = 1 keeps PDN_UART as a pure UART. */
    bool spread_high = false;
    (void) tmc_read_spread_pin(axis, &spread_high);   /* default LOW on failure */
    uint32_t gconf = 0x000000C0 | (spread_high ? (1U << 2) : 0);
    uint32_t gconf_mask = (1U << 7) | (1U << 6) | (1U << 2);
    result = tmc_write_verified(axis, TMC_REG_GCONF, gconf, gconf_mask, &verify);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s: GCONF write/verify failed (0x%08lX)", tmc_axis_name(axis), (unsigned long)verify);
        return result;
    }
    ESP_LOGI(TAG, "%s: GCONF verified — StealthChop forced (SPREAD=%s) (0x%08lX)",
             tmc_axis_name(axis), spread_high ? "HIGH" : "LOW", (unsigned long)verify);

    /* ── IHOLD_IRUN (write-only) ──
     * Field layout: IHOLD [4:0], IRUN [12:8], IHOLDDELAY [19:16]. */
    uint32_t ihold_irun = (uint32_t)mount_profile.hardware.ihold       /* IHOLD [4:0] */
                        | ((uint32_t)mount_profile.hardware.irun << 8) /* IRUN  [12:8] */
                        | (1U << 16);                                  /* IHOLDDELAY = 1 */
    result = tmc_write_only_verified(axis, TMC_REG_IHOLD_IRUN, ihold_irun);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s: IHOLD_IRUN write not accepted", tmc_axis_name(axis));
        return result;
    }

    /* ── TPWMTHRS = 0 (write-only): pure StealthChop at boot, verified via IFCNT ── */
    result = tmc_write_only_verified(axis, TMC_REG_TPWMTHRS, 0);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s: TPWMTHRS=0 write not accepted", tmc_axis_name(axis));
        return result;
    }

    /* ── CHOPCONF (read-write) ── */
    uint8_t mres = 0;
    (void) tmc_microsteps_to_mres(microsteps, &mres);  /* validated by tmc_configure_drivers */
    uint32_t chopconf = (10U << 0)   /* TOFF = 10 */
                      | (5U << 4)    /* HSTRT = 5 */
                      | (2U << 7)    /* HEND = 2 */
                      | (2U << 15)   /* TBL = 2 */
                      | ((uint32_t) mres << 24) /* MRES */
                      | (1U << 28);  /* INTPOL → 256 µsteps */
    uint32_t chopconf_mask = 0x0FU | (0x7U << 4) | (0xFU << 7)
                           | (0x3U << 15) | (1U << 17)
                           | (0xFU << 24) | (1U << 28);
    result = tmc_write_verified(axis, TMC_REG_CHOPCONF, chopconf, chopconf_mask, &verify);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s: CHOPCONF write/verify failed (0x%08lX)", tmc_axis_name(axis), (unsigned long)verify);
        return result;
    }

    uint16_t verified_msteps = 0;
    tmc_mres_to_microsteps((uint8_t)((verify >> 24) & 0x0F), &verified_msteps);

    ESP_LOGI(TAG, "%s: CHOPCONF verified — %u µsteps (0x%08lX)",
             tmc_axis_name(axis), verified_msteps, (unsigned long)verify);

    /* ── PWMCONF: silent StealthChop PWM ──
     * PWM_AUTOSCALE + PWM_AUTOGRAD auto-tune the current regulation for the
     * smoothest, quietest drive; PWM_FREQ = 1 → 35 kHz (inaudible). */
    uint32_t pwmconf = (36U << 0)     /* PWM_OFS = 36 (default) */
                     | (1U << 16)     /* PWM_FREQ = 1 → 35 kHz */
                     | (1U << 18)     /* PWM_AUTOSCALE */
                     | (1U << 19)     /* PWM_AUTOGRAD */
                     | (8U << 24)     /* PWM_REG = 8 (smooth regulation) */
                     | (12U << 28);   /* PWM_LIM = 12 (default) */
    uint32_t pwmconf_mask = 0xFFU | (0xFFU << 8) | (0x3U << 16)
                          | (1U << 18) | (1U << 19)
                          | (0x3U << 20) | (0xFU << 24) | (0xFU << 28);
    result = tmc_write_verified(axis, TMC_REG_PWMCONF, pwmconf, pwmconf_mask, &verify);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s: PWMCONF write/verify failed (0x%08lX)", tmc_axis_name(axis), (unsigned long)verify);
        return result;
    }
    ESP_LOGI(TAG, "%s: PWMCONF verified — StealthChop auto-scale (0x%08lX)", tmc_axis_name(axis), (unsigned long)verify);

    /* ── DRV_STATUS: confirm the chopper mode and cross-check IHOLD ──
     * bit 30 (stealth): 1 = StealthChop, 0 = SpreadCycle. CS_ACTUAL (bits
     * 20:16) reflects IHOLD at standstill, cross-checking the IHOLD_IRUN write. */
    if (tmc_read_register(axis, TMC_REG_DRV_STATUS, &verify) == ESP_OK) {
        bool stealth = (verify & (1U << 30)) != 0;
        uint8_t cs_actual = (uint8_t)((verify >> 16) & 0x1F);
        ESP_LOGI(TAG, "%s: DRV_STATUS=0x%08lX — %s (CS_ACTUAL=%u, IHOLD=%u)",
                 tmc_axis_name(axis), (unsigned long)verify,
                 stealth ? "StealthChop" : "SpreadCycle", cs_actual, (unsigned)mount_profile.hardware.ihold);
        if (!stealth) {
            ESP_LOGW(TAG, "%s: StealthChop expected at standstill — check SPREAD pin (HIGH inverts en_SpreadCycle)",
                     tmc_axis_name(axis));
        }
    } else {
        ESP_LOGW(TAG, "%s: DRV_STATUS read failed — chopper mode unknown", tmc_axis_name(axis));
    }

    ESP_LOGI(TAG, "%s: init complete (µsteps=%u, irun=%u, ihold=%u)",
             tmc_axis_name(axis), verified_msteps,
             (unsigned)mount_profile.hardware.irun, (unsigned)mount_profile.hardware.ihold);
    return ESP_OK;
}

/* ── Shared init helpers ───────────────────────────────────── */

/* Configure and verify every driver's registers. Assumes the UARTs are already
 * installed and the buses have settled.  `microsteps` is the initial resolution
 * (the profile's canonical/tracking resolution) applied to both axes. */
esp_err_t tmc_configure_drivers(uint16_t microsteps) {
    uint8_t mres = 0;
    if (!tmc_microsteps_to_mres(microsteps, &mres)) {
        ESP_LOGE(TAG, "Invalid microstep resolution %u — not a TMC2209 MRES value",
                 (unsigned) microsteps);
        return ESP_FAIL;
    }

    vTaskDelay(pdMS_TO_TICKS(20));

    bool all_ok = true;
    for (size_t i = 0; i < TMC_AXIS_COUNT; i++) {
        if (!tmc_uart_ok[i]) {
            all_ok = false;  /* UART setup already failed for this axis */
            continue;
        }
        esp_err_t result = tmc_init_driver(i, microsteps);
        if (result != ESP_OK) {
            ESP_LOGE(TAG, "Error initialising axis %s", tmc_axis_name(i));
            all_ok = false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }

    if (!all_ok) {
        ESP_LOGE(TAG, "Driver failed UART verification — microsteps not trusted");
        tmc_microsteps = 0;   /* a partial init leaves an inconsistent driver pair */
        tmc2209_set_initialized(false);
        return ESP_FAIL;
    }

    /* same values the drivers were just verified with */
    tmc_microsteps = microsteps;
    tmc_chop_mode = TMC_CHOP_STEALTH;
    tmc_hybrid_threshold = 0;
    tmc2209_set_initialized(true);
    return ESP_OK;
}
