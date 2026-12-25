#define _GNU_SOURCE

#include "bridge.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define BITS_PER_LONG (sizeof(unsigned long) * 8)
#define NBITS(x) ((((x) - 1) / BITS_PER_LONG) + 1)
#define TEST_BIT(bit, array) ((array[(bit) / BITS_PER_LONG] >> ((bit) % BITS_PER_LONG)) & 1UL)
#define SET_BIT(bit, array) (array[(bit) / BITS_PER_LONG] |= 1UL << ((bit) % BITS_PER_LONG))
#define CLEAR_BIT(bit, array) (array[(bit) / BITS_PER_LONG] &= ~(1UL << ((bit) % BITS_PER_LONG)))

#define READ_BATCH 64
#define WRITE_BATCH 128

static volatile sig_atomic_t running = 1;

struct bridge {
    int input_fd;
    int uinput_fd;
    bool verbose;
    bool event_clock;
    uint64_t last_ns;
    unsigned long key_bits[NBITS(KEY_MAX + 1)];
    unsigned long abs_bits[NBITS(ABS_MAX + 1)];
    unsigned long keys_down[NBITS(KEY_MAX + 1)];
    struct axis_filter x;
    struct axis_filter y;
    struct input_event pending[WRITE_BATCH];
    size_t pending_count;
};

static bool is_controller_button(uint16_t code)
{
    return code >= BTN_MISC;
}

static void stop_running(int signal_number)
{
    (void)signal_number;
    running = 0;
}

static sigset_t deliver_stop_signals_only_while_waiting(void)
{
    sigset_t stop_signals;
    sigset_t wait_mask;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    sigprocmask(SIG_BLOCK, &stop_signals, &wait_mask);
    sigdelset(&wait_mask, SIGINT);
    sigdelset(&wait_mask, SIGTERM);

    struct sigaction action = {.sa_handler = stop_running};
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    return wait_mask;
}

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        perror("clock_gettime");
        exit(1);
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t advance_clock(struct bridge *bridge, uint64_t now_ns)
{
    if (now_ns < bridge->last_ns) {
        now_ns = bridge->last_ns;
    }
    bridge->last_ns = now_ns;
    return now_ns;
}

static uint64_t event_time_ns(struct bridge *bridge, const struct input_event *event)
{
    if (!bridge->event_clock) {
        return advance_clock(bridge, monotonic_ns());
    }
    return advance_clock(bridge,
                         (uint64_t)event->input_event_sec * 1000000000ULL +
                         (uint64_t)event->input_event_usec * 1000ULL);
}

static int set_event_capabilities(struct bridge *bridge)
{
    unsigned long event_bits[NBITS(EV_MAX + 1)] = {0};
    int input_fd = bridge->input_fd;
    int uinput_fd = bridge->uinput_fd;

    if (ioctl(input_fd, EVIOCGBIT(0, sizeof(event_bits)), event_bits) < 0) {
        perror("EVIOCGBIT events");
        return -1;
    }

    if (TEST_BIT(EV_KEY, event_bits)) {
        if (ioctl(uinput_fd, UI_SET_EVBIT, EV_KEY) < 0 ||
            ioctl(input_fd, EVIOCGBIT(EV_KEY, sizeof(bridge->key_bits)),
                  bridge->key_bits) < 0) {
            perror("configure keys");
            return -1;
        }
        for (int code = 0; code <= KEY_MAX; code++) {
            if (!TEST_BIT(code, bridge->key_bits)) {
                continue;
            }
            if (!is_controller_button((uint16_t)code)) {
                CLEAR_BIT(code, bridge->key_bits);
                continue;
            }
            if (ioctl(uinput_fd, UI_SET_KEYBIT, code) < 0) {
                perror("UI_SET_KEYBIT");
                return -1;
            }
        }
    }

    if (TEST_BIT(EV_ABS, event_bits)) {
        if (ioctl(uinput_fd, UI_SET_EVBIT, EV_ABS) < 0 ||
            ioctl(input_fd, EVIOCGBIT(EV_ABS, sizeof(bridge->abs_bits)),
                  bridge->abs_bits) < 0) {
            perror("configure absolute axes");
            return -1;
        }
        for (int code = 0; code <= ABS_MAX; code++) {
            if (!TEST_BIT(code, bridge->abs_bits)) {
                continue;
            }
            struct input_absinfo info;
            if (ioctl(input_fd, EVIOCGABS(code), &info) < 0) {
                perror("EVIOCGABS");
                return -1;
            }
            if (ioctl(uinput_fd, UI_SET_ABSBIT, code) < 0) {
                perror("UI_SET_ABSBIT");
                return -1;
            }
            struct uinput_abs_setup abs_setup = {
                .code = (uint16_t)code,
                .absinfo = info,
            };
            if (ioctl(uinput_fd, UI_ABS_SETUP, &abs_setup) < 0) {
                perror("UI_ABS_SETUP");
                return -1;
            }
        }
    }

    if (TEST_BIT(EV_MSC, event_bits)) {
        unsigned long msc_bits[NBITS(MSC_MAX + 1)] = {0};
        if (ioctl(uinput_fd, UI_SET_EVBIT, EV_MSC) < 0 ||
            ioctl(input_fd, EVIOCGBIT(EV_MSC, sizeof(msc_bits)), msc_bits) < 0) {
            perror("configure miscellaneous events");
            return -1;
        }
        for (int code = 0; code <= MSC_MAX; code++) {
            if (TEST_BIT(code, msc_bits) && ioctl(uinput_fd, UI_SET_MSCBIT, code) < 0) {
                perror("UI_SET_MSCBIT");
                return -1;
            }
        }
    }

    return 0;
}

static int create_virtual_device(struct bridge *bridge)
{
    bridge->uinput_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (bridge->uinput_fd < 0) {
        perror("open /dev/uinput");
        return -1;
    }

    struct input_id source_id = {0};
    if (set_event_capabilities(bridge) < 0) {
        goto fail;
    }
    if (ioctl(bridge->input_fd, EVIOCGID, &source_id) < 0) {
        perror("EVIOCGID");
        goto fail;
    }

    struct uinput_setup setup = {0};
    setup.id = source_id;
    setup.id.bustype = BUS_VIRTUAL;
    snprintf(setup.name, UINPUT_MAX_NAME_SIZE, VIRTUAL_DEVICE_NAME);

    if (ioctl(bridge->uinput_fd, UI_DEV_SETUP, &setup) < 0 ||
        ioctl(bridge->uinput_fd, UI_DEV_CREATE) < 0) {
        perror("create uinput device");
        goto fail;
    }
    return 0;

fail:
    close(bridge->uinput_fd);
    bridge->uinput_fd = -1;
    return -1;
}

static bool flush_events(struct bridge *bridge)
{
    if (bridge->pending_count == 0) {
        return true;
    }
    size_t size = bridge->pending_count * sizeof(bridge->pending[0]);
    bridge->pending_count = 0;
    ssize_t written = write(bridge->uinput_fd, bridge->pending, size);
    if (written == (ssize_t)size) {
        return true;
    }
    if (written < 0) {
        perror("write uinput events");
    } else {
        fprintf(stderr, "short write to uinput\n");
    }
    return false;
}

static bool queue_event(struct bridge *bridge, uint16_t type, uint16_t code, int32_t value)
{
    if (bridge->pending_count == WRITE_BATCH && !flush_events(bridge)) {
        return false;
    }
    bridge->pending[bridge->pending_count++] = (struct input_event){
        .type = type,
        .code = code,
        .value = value,
    };
    return true;
}

static void log_event(uint16_t axis, enum filter_event event)
{
    static const char *const messages[FILTER_EVENT_COUNT] = {
        [FILTER_GATE_STARTED] = "reversal gate started",
        [FILTER_GATE_DISCARDED] = "transient discarded",
        [FILTER_GATE_COMMITTED] = "sustained reversal committed",
        [FILTER_SNAP_STARTED] = "ballistic snapback suppression started",
        [FILTER_SNAP_DISCARDED] = "ballistic snapback discarded",
        [FILTER_SNAP_COMMITTED] = "sustained ballistic reversal committed",
    };
    if (messages[event]) {
        fprintf(stderr, "%s: %s\n", axis == ABS_X ? "ABS_X" : "ABS_Y", messages[event]);
    }
}

static bool queue_result(struct bridge *bridge, uint16_t axis, struct filter_result result)
{
    if (bridge->verbose) {
        log_event(axis, result.event);
    }
    return !result.emit || queue_event(bridge, EV_ABS, axis, result.value);
}

static bool filter_axis(struct bridge *bridge, uint16_t axis, int value, uint64_t now_ns)
{
    struct axis_filter *filter = axis == ABS_X ? &bridge->x : &bridge->y;
    return queue_result(bridge, axis, axis_filter_input(filter, value, now_ns));
}

static bool is_filtered_axis(uint16_t code)
{
    return code == ABS_X || code == ABS_Y;
}

static void remember_key(struct bridge *bridge, uint16_t code, bool down)
{
    if (down) {
        SET_BIT(code, bridge->keys_down);
    } else {
        CLEAR_BIT(code, bridge->keys_down);
    }
}

static bool forward_event(struct bridge *bridge, const struct input_event *event)
{
    switch (event->type) {
    case EV_ABS:
        if (is_filtered_axis(event->code)) {
            return filter_axis(bridge, event->code, event->value,
                               event_time_ns(bridge, event));
        }
        break;
    case EV_KEY:
        if (!is_controller_button(event->code) || event->code > KEY_MAX) {
            return true;
        }
        remember_key(bridge, event->code, event->value != 0);
        break;
    case EV_FF:
    case EV_UINPUT:
        return true;
    }
    return queue_event(bridge, event->type, event->code, event->value);
}

static bool resync_after_dropped_events(struct bridge *bridge)
{
    unsigned long key_state[NBITS(KEY_MAX + 1)] = {0};
    if (ioctl(bridge->input_fd, EVIOCGKEY(sizeof(key_state)), key_state) < 0) {
        perror("EVIOCGKEY");
        return false;
    }
    for (int code = BTN_MISC; code <= KEY_MAX; code++) {
        bool down = TEST_BIT(code, key_state);
        if (!TEST_BIT(code, bridge->key_bits) ||
            down == (bool)TEST_BIT(code, bridge->keys_down)) {
            continue;
        }
        remember_key(bridge, (uint16_t)code, down);
        if (!queue_event(bridge, EV_KEY, (uint16_t)code, down)) {
            return false;
        }
    }

    uint64_t now_ns = advance_clock(bridge, monotonic_ns());
    for (int code = 0; code <= ABS_MAX; code++) {
        if (!TEST_BIT(code, bridge->abs_bits)) {
            continue;
        }
        struct input_absinfo info;
        if (ioctl(bridge->input_fd, EVIOCGABS(code), &info) < 0) {
            perror("EVIOCGABS");
            return false;
        }
        bool queued = is_filtered_axis((uint16_t)code)
            ? filter_axis(bridge, (uint16_t)code, info.value, now_ns)
            : queue_event(bridge, EV_ABS, (uint16_t)code, info.value);
        if (!queued) {
            return false;
        }
    }

    if (bridge->verbose) {
        fprintf(stderr, "Events were dropped; resynchronized controller state\n");
    }
    return queue_event(bridge, EV_SYN, SYN_REPORT, 0);
}

static uint64_t next_deadline(const struct bridge *bridge)
{
    uint64_t x_deadline = axis_filter_deadline(&bridge->x);
    uint64_t y_deadline = axis_filter_deadline(&bridge->y);
    if (x_deadline && y_deadline) {
        return x_deadline < y_deadline ? x_deadline : y_deadline;
    }
    return x_deadline ? x_deadline : y_deadline;
}

static bool release_due_holds(struct bridge *bridge, uint64_t now_ns)
{
    struct filter_result x_tick = axis_filter_tick(&bridge->x, now_ns);
    struct filter_result y_tick = axis_filter_tick(&bridge->y, now_ns);
    return queue_result(bridge, ABS_X, x_tick) &&
        queue_result(bridge, ABS_Y, y_tick) &&
        (!(x_tick.emit || y_tick.emit) ||
         queue_event(bridge, EV_SYN, SYN_REPORT, 0)) &&
        flush_events(bridge);
}

static int wait_for_input(const struct bridge *bridge, uint64_t now_ns,
                          const sigset_t *wait_mask)
{
    struct timespec timeout;
    uint64_t deadline = next_deadline(bridge);
    if (deadline) {
        uint64_t remaining_ns = deadline > now_ns ? deadline - now_ns : 0;
        timeout.tv_sec = (time_t)(remaining_ns / 1000000000ULL);
        timeout.tv_nsec = (long)(remaining_ns % 1000000000ULL);
    }
    struct pollfd descriptor = {.fd = bridge->input_fd, .events = POLLIN};
    return ppoll(&descriptor, 1, deadline ? &timeout : NULL, wait_mask);
}

static bool forward_batch(struct bridge *bridge, const struct input_event *events,
                          size_t count, bool *dropping)
{
    for (size_t i = 0; i < count; i++) {
        const struct input_event *event = &events[i];
        if (event->type == EV_SYN && event->code == SYN_DROPPED) {
            *dropping = true;
        } else if (!*dropping) {
            if (!forward_event(bridge, event)) {
                return false;
            }
        } else if (event->type == EV_SYN && event->code == SYN_REPORT) {
            *dropping = false;
            if (!resync_after_dropped_events(bridge)) {
                return false;
            }
        }
    }
    return flush_events(bridge);
}

static bool forward_until_stopped(struct bridge *bridge, const sigset_t *wait_mask)
{
    bool dropping = false;

    while (running) {
        uint64_t now_ns = advance_clock(bridge, monotonic_ns());
        if (!release_due_holds(bridge, now_ns)) {
            return false;
        }

        int ready = wait_for_input(bridge, now_ns, wait_mask);
        if (ready < 0 && errno != EINTR) {
            perror("poll");
            return false;
        }
        if (ready <= 0) {
            continue;
        }

        struct input_event events[READ_BATCH];
        ssize_t bytes = read(bridge->input_fd, events, sizeof(events));
        if (bytes < 0) {
            if (errno == EAGAIN || errno == EINTR) {
                continue;
            }
            if (errno == ENODEV) {
                fprintf(stderr, "Controller disconnected; stopping.\n");
                return true;
            }
            perror("read controller");
            return false;
        }
        if (!forward_batch(bridge, events, (size_t)bytes / sizeof(events[0]),
                           &dropping)) {
            return false;
        }
    }
    return true;
}

static bool init_axis(int input_fd, int axis, struct axis_filter *filter,
                      const struct filter_config *config)
{
    struct input_absinfo info;
    if (ioctl(input_fd, EVIOCGABS(axis), &info) < 0) {
        perror("read left-stick axis information");
        return false;
    }
    axis_filter_init(filter, info.minimum, info.maximum, info.value, config);
    return true;
}

static void print_start(const char *path, const struct filter_config *config)
{
    fprintf(stderr,
            "Filtering %s as '" VIRTUAL_DEVICE_NAME "'\n"
            "deadzone=%g%% strong=%g%% crossing=%g%% commit=%g%% gate=%gms "
            "window=%gms reset=%gms snap=%g/%gms; Ctrl-C stops safely\n",
            path, config->deadzone_percent, config->strong_percent,
            config->crossing_percent, config->commit_percent, config->gate_ms,
            config->crossing_window_ms, config->neutral_reset_ms,
            config->snap_partial_ms, config->snap_hard_ms);
}

static void print_axis_counts(const char *name, const uint64_t *counts)
{
    fprintf(stderr, "%s gates: %llu/%llu/%llu, snap: %llu/%llu/%llu\n", name,
            (unsigned long long)counts[FILTER_GATE_STARTED],
            (unsigned long long)counts[FILTER_GATE_DISCARDED],
            (unsigned long long)counts[FILTER_GATE_COMMITTED],
            (unsigned long long)counts[FILTER_SNAP_STARTED],
            (unsigned long long)counts[FILTER_SNAP_DISCARDED],
            (unsigned long long)counts[FILTER_SNAP_COMMITTED]);
}

bool bridge_run(int input_fd, const char *path, const struct settings *settings)
{
    struct bridge bridge = {.input_fd = input_fd, .verbose = settings->verbose};
    if (!init_axis(input_fd, ABS_X, &bridge.x, &settings->filter) ||
        !init_axis(input_fd, ABS_Y, &bridge.y, &settings->filter) ||
        create_virtual_device(&bridge) < 0) {
        return false;
    }

    bool succeeded = false;
    if (ioctl(input_fd, EVIOCGRAB, 1) < 0) {
        perror("EVIOCGRAB");
    } else {
        int clock_id = CLOCK_MONOTONIC;
        bridge.event_clock = ioctl(input_fd, EVIOCSCLOCKID, &clock_id) == 0;
        sigset_t wait_mask = deliver_stop_signals_only_while_waiting();

        print_start(path, &settings->filter);
        succeeded = forward_until_stopped(&bridge, &wait_mask);
        fprintf(stderr, "Holds (started / dropped as bounces / passed as movement):\n");
        print_axis_counts("X", bridge.x.event_counts);
        print_axis_counts("Y", bridge.y.event_counts);
        ioctl(input_fd, EVIOCGRAB, 0);
    }
    ioctl(bridge.uinput_fd, UI_DEV_DESTROY);
    close(bridge.uinput_fd);
    return succeeded;
}
