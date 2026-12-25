#include "filter.h"

#include <stdlib.h>
#include <string.h>

static int sign_of(int value)
{
    return (value > 0) - (value < 0);
}

static int offset_from_center(const struct axis_filter *filter, int raw_value)
{
    int offset = raw_value - filter->center;
    return abs(offset) <= filter->deadzone ? 0 : offset;
}

static struct filter_result output(struct axis_filter *filter,
                                   int offset,
                                   enum filter_event event)
{
    struct filter_result result = {
        .emit = offset != filter->output_offset,
        .value = filter->center + offset,
        .event = event,
    };
    filter->output_offset = offset;
    filter->event_counts[event]++;
    return result;
}

static struct filter_result accept_direction(struct axis_filter *filter,
                                             enum filter_event event)
{
    filter->phase = FILTER_PASSING;
    filter->stable_sign = sign_of(filter->offset);
    filter->peak_magnitude = abs(filter->offset);
    filter->neutral_since_ns = 0;
    return output(filter, filter->offset, event);
}

static struct filter_result discard_hold(struct axis_filter *filter,
                                         uint64_t now_ns,
                                         enum filter_event event)
{
    filter->phase = FILTER_PASSING;
    filter->neutral_since_ns = now_ns;
    return output(filter, 0, event);
}

void filter_config_defaults(struct filter_config *config)
{
    config->deadzone_percent = 6.0;
    config->strong_percent = 70.0;
    config->crossing_percent = 25.0;
    config->commit_percent = 80.0;
    config->gate_ms = 13.0;
    config->crossing_window_ms = 24.0;
    config->neutral_reset_ms = 50.0;
    config->snap_partial_ms = 35.0;
    config->snap_hard_ms = 120.0;
}

static bool in_range(double value, double minimum, double maximum)
{
    return value >= minimum && value <= maximum;
}

const char *filter_config_problem(const struct filter_config *config)
{
    if (!in_range(config->deadzone_percent, 0.0, 99.0)) {
        return "deadzone must be between 0 and 99 percent";
    }
    if (!in_range(config->strong_percent, 1.0, 100.0) ||
        !in_range(config->crossing_percent, 1.0, 100.0) ||
        !in_range(config->commit_percent, 1.0, 100.0)) {
        return "strong, crossing and commit must be between 1 and 100 percent";
    }
    if (config->strong_percent <= config->deadzone_percent ||
        config->commit_percent <= config->deadzone_percent) {
        return "strong and commit must be larger than the deadzone";
    }
    if (!in_range(config->gate_ms, 0.0, 1000.0) ||
        !in_range(config->crossing_window_ms, 0.0, 1000.0) ||
        !in_range(config->neutral_reset_ms, 0.0, 1000.0) ||
        !in_range(config->snap_partial_ms, 0.0, 1000.0) ||
        !in_range(config->snap_hard_ms, 0.0, 1000.0)) {
        return "times must be between 0 and 1000 ms";
    }
    if (config->snap_partial_ms > config->snap_hard_ms) {
        return "snap partial time must not exceed snap hard time";
    }
    return NULL;
}

static uint64_t ms_to_ns(double ms)
{
    return (uint64_t)(ms * 1000000.0);
}

void axis_filter_init(struct axis_filter *filter,
                      int minimum,
                      int maximum,
                      int initial_value,
                      const struct filter_config *config)
{
    memset(filter, 0, sizeof(*filter));
    filter->center = (int)(((int64_t)minimum + (int64_t)maximum + 1) / 2);

    int negative_radius = filter->center - minimum;
    int positive_radius = maximum - filter->center;
    int radius = negative_radius > positive_radius ? negative_radius : positive_radius;

    filter->deadzone = (int)(radius * config->deadzone_percent / 100.0);
    filter->strong_threshold = (int)(radius * config->strong_percent / 100.0);
    filter->crossing_threshold = (int)(radius * config->crossing_percent / 100.0);
    filter->commit_threshold = (int)(radius * config->commit_percent / 100.0);
    filter->gate_ns = ms_to_ns(config->gate_ms);
    filter->crossing_window_ns = ms_to_ns(config->crossing_window_ms);
    filter->neutral_reset_ns = ms_to_ns(config->neutral_reset_ms);
    filter->snap_partial_ns = ms_to_ns(config->snap_partial_ms);
    filter->snap_hard_ns = ms_to_ns(config->snap_hard_ms);

    filter->offset = offset_from_center(filter, initial_value);
    filter->output_offset = filter->offset;
    filter->stable_sign = sign_of(filter->offset);
    filter->peak_magnitude = abs(filter->offset);
}

static bool crossed_center_fast(const struct axis_filter *filter, uint64_t now_ns)
{
    return filter->last_pushed_ns != 0 &&
        sign_of(filter->offset) != sign_of(filter->last_pushed_offset) &&
        now_ns - filter->last_pushed_ns <= filter->crossing_window_ns &&
        abs(filter->offset - filter->last_pushed_offset) >=
            filter->crossing_threshold;
}

static struct filter_result start_snap(struct axis_filter *filter, uint64_t now_ns)
{
    filter->phase = FILTER_SNAPPING;
    filter->snap_origin_sign = filter->stable_sign;
    filter->hold_deadline_ns = now_ns + filter->snap_partial_ns;
    filter->snap_hard_deadline_ns = now_ns + filter->snap_hard_ns;
    return output(filter, 0, FILTER_SNAP_STARTED);
}

static struct filter_result start_gate(struct axis_filter *filter, uint64_t now_ns)
{
    filter->phase = FILTER_GATED;
    filter->hold_deadline_ns = now_ns + filter->gate_ns;
    return output(filter, 0, FILTER_GATE_STARTED);
}

static struct filter_result pass(struct axis_filter *filter, uint64_t now_ns)
{
    if (filter->offset == 0) {
        if (filter->neutral_since_ns == 0) {
            filter->neutral_since_ns = now_ns;
        }
        return output(filter, 0, FILTER_NO_EVENT);
    }

    int magnitude = abs(filter->offset);
    if (filter->stable_sign == sign_of(filter->offset)) {
        int peak = filter->peak_magnitude;
        struct filter_result result = accept_direction(filter, FILTER_NO_EVENT);
        filter->peak_magnitude = magnitude > peak ? magnitude : peak;
        return result;
    }

    if (filter->stable_sign != 0 && filter->peak_magnitude >= filter->strong_threshold) {
        bool neutral_was_brief = filter->neutral_since_ns == 0 ||
            now_ns - filter->neutral_since_ns < filter->neutral_reset_ns;
        if (crossed_center_fast(filter, now_ns)) {
            if (magnitude < filter->commit_threshold) {
                return start_snap(filter, now_ns);
            }
        } else if (neutral_was_brief) {
            return start_gate(filter, now_ns);
        }
    }
    return accept_direction(filter, FILTER_NO_EVENT);
}

static struct filter_result suppress_snap(struct axis_filter *filter, uint64_t now_ns)
{
    if (filter->offset == 0) {
        return discard_hold(filter, now_ns, FILTER_SNAP_DISCARDED);
    }
    if (abs(filter->offset) >= filter->commit_threshold) {
        return accept_direction(filter, FILTER_SNAP_COMMITTED);
    }
    if (sign_of(filter->offset) == filter->snap_origin_sign) {
        filter->hold_deadline_ns = filter->snap_hard_deadline_ns;
    }
    return output(filter, 0, FILTER_NO_EVENT);
}

struct filter_result axis_filter_input(struct axis_filter *filter,
                                       int raw_value,
                                       uint64_t now_ns)
{
    filter->offset = offset_from_center(filter, raw_value);

    struct filter_result result = {0};
    switch (filter->phase) {
    case FILTER_PASSING:
        result = pass(filter, now_ns);
        break;
    case FILTER_GATED:
        if (filter->offset == 0) {
            result = discard_hold(filter, now_ns, FILTER_GATE_DISCARDED);
        }
        break;
    case FILTER_SNAPPING:
        result = suppress_snap(filter, now_ns);
        break;
    }

    if (filter->offset != 0) {
        filter->last_pushed_offset = filter->offset;
        filter->last_pushed_ns = now_ns;
    }
    return result;
}

struct filter_result axis_filter_tick(struct axis_filter *filter,
                                      uint64_t now_ns)
{
    if (filter->phase == FILTER_PASSING || now_ns < filter->hold_deadline_ns) {
        return (struct filter_result){0};
    }
    return accept_direction(filter, filter->phase == FILTER_GATED
                                        ? FILTER_GATE_COMMITTED
                                        : FILTER_SNAP_COMMITTED);
}

uint64_t axis_filter_deadline(const struct axis_filter *filter)
{
    return filter->phase == FILTER_PASSING ? 0 : filter->hold_deadline_ns;
}
