/* Host PCNT mock — maps each PCNT unit to an axis (in creation order) and returns
 * that axis's STEP rising-edge count from the GPIO mock, wrapped to the native
 * 16-bit signed range.  This simulates the external STEP -> GPIO41/42 feedback. */

#include "driver/pulse_cnt.h"

#include "host_internal.h"

#include <stdlib.h>

struct pcnt_unit_t {
    int axis;
};

struct pcnt_chan_t {
    int axis;
};

static int s_axis_sequence = 0;

esp_err_t pcnt_new_unit(const pcnt_unit_config_t *config, pcnt_unit_handle_t *ret_unit) {
    (void) config;
    if (!ret_unit) return ESP_ERR_INVALID_ARG;
    struct pcnt_unit_t *u = calloc(1, sizeof(*u));
    if (!u) return ESP_ERR_NO_MEM;
    u->axis = s_axis_sequence++;
    *ret_unit = u;
    return ESP_OK;
}

esp_err_t pcnt_new_channel(pcnt_unit_handle_t unit, const pcnt_chan_config_t *config,
                           pcnt_channel_handle_t *ret_chan) {
    (void) config;
    if (!unit || !ret_chan) return ESP_ERR_INVALID_ARG;
    struct pcnt_chan_t *c = calloc(1, sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    c->axis = unit->axis;
    *ret_chan = c;
    return ESP_OK;
}

esp_err_t pcnt_channel_set_edge_action(pcnt_channel_handle_t chan,
                                       pcnt_channel_edge_action_t pos_act,
                                       pcnt_channel_edge_action_t neg_act) {
    (void) chan; (void) pos_act; (void) neg_act;
    return ESP_OK;
}

esp_err_t pcnt_channel_set_level_action(pcnt_channel_handle_t chan,
                                        pcnt_channel_level_action_t high_act,
                                        pcnt_channel_level_action_t low_act) {
    (void) chan; (void) high_act; (void) low_act;
    return ESP_OK;
}

esp_err_t pcnt_unit_add_watch_point(pcnt_unit_handle_t unit, int watch_point) {
    (void) unit; (void) watch_point;
    return ESP_OK;
}

esp_err_t pcnt_unit_clear_count(pcnt_unit_handle_t unit) {
    (void) unit;
    return ESP_OK;   /* the mock count derives from the GPIO mock; no local count to clear */
}

esp_err_t pcnt_unit_enable(pcnt_unit_handle_t unit) {
    (void) unit;
    return ESP_OK;
}

esp_err_t pcnt_unit_start(pcnt_unit_handle_t unit) {
    (void) unit;
    return ESP_OK;
}

esp_err_t pcnt_unit_get_count(pcnt_unit_handle_t unit, int *value) {
    if (!unit || !value) return ESP_ERR_INVALID_ARG;
    /* The real unit uses accum_count, so pcnt_unit_get_count returns the exact accumulated
     * count (the hardware resets to zero at the limit and the driver adds the limit back on
     * each overflow).  The GPIO mock counts the same rising edges the generator emits. */
    *value = host_step_count_axis(unit->axis);
    return ESP_OK;
}
