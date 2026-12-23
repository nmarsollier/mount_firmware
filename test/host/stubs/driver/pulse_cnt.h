#pragma once
/* Minimal PCNT driver stub for the host harness — enough of the ESP-IDF API for
 * stepcheck_pcnt.c to compile and run against a mock counter.  The mock's
 * pcnt_unit_get_count returns the per-axis STEP rising-edge count recorded by the
 * GPIO mock, simulating the external STEP -> GPIO41/42 feedback wiring. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct pcnt_unit_t *pcnt_unit_handle_t;
typedef struct pcnt_chan_t *pcnt_channel_handle_t;

typedef enum {
    PCNT_CLK_SRC_DEFAULT = 0,
} pcnt_clock_source_t;

typedef struct {
    pcnt_clock_source_t clk_src;
    int low_limit;
    int high_limit;
    int intr_priority;
    struct {
        uint32_t accum_count : 1;
    } flags;
} pcnt_unit_config_t;

typedef struct {
    int edge_gpio_num;
    int level_gpio_num;
    struct {
        uint32_t invert_edge_input : 1;
        uint32_t invert_level_input : 1;
        uint32_t virt_edge_io_level : 1;
        uint32_t virt_level_io_level : 1;
    } flags;
} pcnt_chan_config_t;

typedef enum {
    PCNT_CHANNEL_EDGE_ACTION_HOLD = 0,
    PCNT_CHANNEL_EDGE_ACTION_INCREASE,
    PCNT_CHANNEL_EDGE_ACTION_DECREASE,
} pcnt_channel_edge_action_t;

typedef enum {
    PCNT_CHANNEL_LEVEL_ACTION_KEEP = 0,
    PCNT_CHANNEL_LEVEL_ACTION_INVERSE,
    PCNT_CHANNEL_LEVEL_ACTION_HOLD,
} pcnt_channel_level_action_t;

esp_err_t pcnt_new_unit(const pcnt_unit_config_t *config, pcnt_unit_handle_t *ret_unit);
esp_err_t pcnt_new_channel(pcnt_unit_handle_t unit, const pcnt_chan_config_t *config,
                           pcnt_channel_handle_t *ret_chan);
esp_err_t pcnt_channel_set_edge_action(pcnt_channel_handle_t chan,
                                       pcnt_channel_edge_action_t pos_act,
                                       pcnt_channel_edge_action_t neg_act);
esp_err_t pcnt_channel_set_level_action(pcnt_channel_handle_t chan,
                                        pcnt_channel_level_action_t high_act,
                                        pcnt_channel_level_action_t low_act);
esp_err_t pcnt_unit_add_watch_point(pcnt_unit_handle_t unit, int watch_point);
esp_err_t pcnt_unit_clear_count(pcnt_unit_handle_t unit);
esp_err_t pcnt_unit_enable(pcnt_unit_handle_t unit);
esp_err_t pcnt_unit_start(pcnt_unit_handle_t unit);
esp_err_t pcnt_unit_get_count(pcnt_unit_handle_t unit, int *value);
