#ifndef SNUB_FILTER_H
#define SNUB_FILTER_H

#include <stdbool.h>
#include <stdint.h>

struct filter_config {
    double deadzone_percent;
    double strong_percent;
    double crossing_percent;
    double commit_percent;
    double gate_ms;
    double crossing_window_ms;
    double neutral_reset_ms;
    double snap_partial_ms;
    double snap_hard_ms;
};

enum filter_phase {
    FILTER_PASSING,
    FILTER_GATED,
    FILTER_SNAPPING,
};

enum filter_event {
    FILTER_NO_EVENT,
    FILTER_GATE_STARTED,
    FILTER_GATE_DISCARDED,
    FILTER_GATE_COMMITTED,
    FILTER_SNAP_STARTED,
    FILTER_SNAP_DISCARDED,
    FILTER_SNAP_COMMITTED,
    FILTER_EVENT_COUNT,
};

struct axis_filter {
    int center;
    int deadzone;
    int strong_threshold;
    int crossing_threshold;
    int commit_threshold;
    uint64_t gate_ns;
    uint64_t crossing_window_ns;
    uint64_t neutral_reset_ns;
    uint64_t snap_partial_ns;
    uint64_t snap_hard_ns;

    enum filter_phase phase;
    int offset;
    int output_offset;
    int stable_sign;
    int peak_magnitude;
    uint64_t neutral_since_ns;
    int last_pushed_offset;
    uint64_t last_pushed_ns;

    uint64_t hold_deadline_ns;
    uint64_t snap_hard_deadline_ns;
    int snap_origin_sign;

    uint64_t event_counts[FILTER_EVENT_COUNT];
};

struct filter_result {
    bool emit;
    int value;
    enum filter_event event;
};

void filter_config_defaults(struct filter_config *config);

const char *filter_config_problem(const struct filter_config *config);

void axis_filter_init(struct axis_filter *filter,
                      int minimum,
                      int maximum,
                      int initial_value,
                      const struct filter_config *config);

struct filter_result axis_filter_input(struct axis_filter *filter,
                                       int raw_value,
                                       uint64_t now_ns);

struct filter_result axis_filter_tick(struct axis_filter *filter,
                                      uint64_t now_ns);

uint64_t axis_filter_deadline(const struct axis_filter *filter);

#endif
