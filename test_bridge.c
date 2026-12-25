#define _GNU_SOURCE

#include "bridge.h"

#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void sleep_ms(long ms)
{
    struct timespec pause = {.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000L};
    nanosleep(&pause, NULL);
}

static int create_controller(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        perror("open /dev/uinput");
        exit(1);
    }
    struct uinput_setup setup = {
        .id = {.bustype = BUS_USB, .vendor = 0x045e, .product = 0x0b00},
        .name = "SNUB test controller",
    };
    assert(ioctl(fd, UI_SET_EVBIT, EV_KEY) == 0);
    assert(ioctl(fd, UI_SET_KEYBIT, BTN_SOUTH) == 0);
    assert(ioctl(fd, UI_SET_KEYBIT, KEY_A) == 0);
    assert(ioctl(fd, UI_SET_EVBIT, EV_ABS) == 0);
    for (int axis = ABS_X; axis <= ABS_RZ; axis++) {
        struct uinput_abs_setup abs_setup = {
            .code = (__u16)axis,
            .absinfo = {.minimum = -32768, .maximum = 32767},
        };
        assert(ioctl(fd, UI_ABS_SETUP, &abs_setup) == 0);
    }
    assert(ioctl(fd, UI_DEV_SETUP, &setup) == 0);
    assert(ioctl(fd, UI_DEV_CREATE) == 0);
    return fd;
}

static int open_event_device(const char *name)
{
    for (int attempt = 0; attempt < 100; attempt++) {
        DIR *directory = opendir("/dev/input");
        const struct dirent *entry;
        while ((entry = readdir(directory)) != NULL) {
            char path[PATH_MAX];
            char found[256] = "";
            snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
            int fd = strncmp(entry->d_name, "event", 5) == 0
                ? open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
            if (fd >= 0) {
                ioctl(fd, EVIOCGNAME(sizeof(found)), found);
                if (strcmp(found, name) == 0) {
                    closedir(directory);
                    return fd;
                }
                close(fd);
            }
        }
        closedir(directory);
        sleep_ms(50);
    }
    fprintf(stderr, "%s did not appear\n", name);
    exit(1);
}

static void send(int fd, __u16 type, __u16 code, int value)
{
    struct input_event events[] = {
        {.type = type, .code = code, .value = value},
        {.type = EV_SYN, .code = SYN_REPORT},
    };
    assert(write(fd, events, sizeof(events)) == (ssize_t)sizeof(events));
}

static void expect(int fd, __u16 type, __u16 code, int value)
{
    struct pollfd descriptor = {.fd = fd, .events = POLLIN};
    while (poll(&descriptor, 1, 1000) == 1) {
        struct input_event event;
        assert(read(fd, &event, sizeof(event)) == (ssize_t)sizeof(event));
        if (event.type == EV_SYN) {
            continue;
        }
        if (event.type == type && event.code == code && event.value == value) {
            return;
        }
        fprintf(stderr, "Expected %d/%d=%d, got %d/%d=%d\n", type, code, value,
                event.type, event.code, event.value);
        exit(1);
    }
    fprintf(stderr, "Expected %d/%d=%d, got nothing\n", type, code, value);
    exit(1);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    pid_t snub = fork();
    assert(snub >= 0);
    if (snub == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        char *environment[] = {"SNUB_CONFIG=/dev/null", NULL};
        execle("./snub", "snub", "--wait", (char *)NULL, environment);
        _exit(127);
    }
    sleep_ms(200);
    assert(waitpid(snub, NULL, WNOHANG) == 0);

    int controller = create_controller();
    int game = open_event_device(VIRTUAL_DEVICE_NAME);
    unsigned char keys[KEY_MAX / 8 + 1] = {0};
    assert(ioctl(game, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0);
    assert(!(keys[KEY_A / 8] >> (KEY_A % 8) & 1));
    sleep_ms(200);

    send(controller, EV_KEY, BTN_SOUTH, 1);
    expect(game, EV_KEY, BTN_SOUTH, 1);
    send(controller, EV_ABS, ABS_RX, 1234);
    expect(game, EV_ABS, ABS_RX, 1234);

    send(controller, EV_ABS, ABS_X, -32767);
    expect(game, EV_ABS, ABS_X, -32767);
    send(controller, EV_ABS, ABS_X, 16000);
    expect(game, EV_ABS, ABS_X, 0);
    send(controller, EV_ABS, ABS_X, 0);
    sleep_ms(150);

    send(controller, EV_ABS, ABS_Y, 32767);
    expect(game, EV_ABS, ABS_Y, 32767);
    send(controller, EV_ABS, ABS_Y, -16000);
    expect(game, EV_ABS, ABS_Y, 0);
    expect(game, EV_ABS, ABS_Y, -16000);

    ioctl(controller, UI_DEV_DESTROY);
    int status;
    assert(waitpid(snub, &status, 0) == snub);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    puts("bridge test passed");
    return 0;
}
