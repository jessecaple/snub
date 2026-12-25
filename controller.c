#define _GNU_SOURCE

#include "controller.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define INPUT_DIRECTORY "/dev/input"
#define SYSFS_DIRECTORY "/sys/class/input"

static bool is_bluetooth(const struct input_id *id)
{
    return id->vendor == 0x045e && id->bustype == BUS_BLUETOOTH && id->product == 0x0b22;
}

static bool is_supported(const struct input_id *id)
{
    return is_bluetooth(id) ||
        (id->vendor == 0x045e && id->bustype == BUS_USB && id->product == 0x0b00);
}

static bool read_attribute(const char *event, const char *attribute,
                           char *text, size_t size)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), SYSFS_DIRECTORY "/%s/device/%s", event, attribute);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    ssize_t length = read(fd, text, size - 1);
    close(fd);
    if (length <= 0) {
        return false;
    }
    text[length] = '\0';
    text[strcspn(text, "\n")] = '\0';
    return true;
}

static bool read_id(const char *event, const char *attribute, __u16 *value)
{
    char text[16];
    if (!read_attribute(event, attribute, text, sizeof(text))) {
        return false;
    }
    *value = (__u16)strtoul(text, NULL, 16);
    return true;
}

static bool find_event(bool (*matches)(const struct input_id *), char *event, size_t size)
{
    DIR *directory = opendir(SYSFS_DIRECTORY);
    if (directory == NULL) {
        return false;
    }
    bool found = false;
    const struct dirent *entry;
    while (!found && (entry = readdir(directory)) != NULL) {
        struct input_id id = {0};
        found = strncmp(entry->d_name, "event", 5) == 0 &&
            strlen(entry->d_name) < size &&
            read_id(entry->d_name, "id/vendor", &id.vendor) &&
            read_id(entry->d_name, "id/product", &id.product) &&
            read_id(entry->d_name, "id/bustype", &id.bustype) &&
            matches(&id);
        if (found) {
            strcpy(event, entry->d_name);
        }
    }
    closedir(directory);
    return found;
}

int controller_open(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        perror(path);
        return -1;
    }
    struct input_id id = {0};
    if (ioctl(fd, EVIOCGID, &id) < 0) {
        perror("EVIOCGID");
        close(fd);
        return -1;
    }
    if (!is_supported(&id)) {
        fprintf(stderr,
                "Refusing unexpected device: %s (bus=%04x vendor=%04x product=%04x)\n",
                path, id.bustype, id.vendor, id.product);
        close(fd);
        return -1;
    }
    return fd;
}

static int watch_input_directory(void)
{
    int watch = inotify_init1(IN_CLOEXEC);
    if (watch < 0 ||
        inotify_add_watch(watch, INPUT_DIRECTORY, IN_CREATE | IN_ATTRIB) < 0) {
        perror("watch " INPUT_DIRECTORY);
        if (watch >= 0) {
            close(watch);
        }
        return -1;
    }
    return watch;
}

static bool wait_for_change(int watch)
{
    char changes[4096];
    while (read(watch, changes, sizeof(changes)) < 0) {
        if (errno != EINTR) {
            perror("wait for controller");
            return false;
        }
    }
    return true;
}

int controller_find(char *path, size_t size, bool wait)
{
    int watch = -1;
    if (wait && (watch = watch_input_directory()) < 0) {
        return -1;
    }
    int fd = -1;
    bool denied = false;
    for (;;) {
        char event[NAME_MAX + 1];
        if (find_event(is_supported, event, sizeof(event))) {
            snprintf(path, size, INPUT_DIRECTORY "/%s", event);
            if (!wait || access(path, R_OK) == 0) {
                fd = controller_open(path);
                break;
            }
            if (!denied) {
                fprintf(stderr,
                        "Controller connected without read permission yet; "
                        "waiting to start automatically: %s\n", path);
                denied = true;
            }
        } else if (!wait) {
            fprintf(stderr,
                    "No Elite Series 2 connected over USB or Bluetooth; exiting.\n");
            break;
        }
        if (!wait_for_change(watch)) {
            break;
        }
    }
    if (watch >= 0) {
        close(watch);
    }
    return fd;
}

bool controller_print_bluetooth_address(void)
{
    char event[NAME_MAX + 1];
    char address[32];
    if (!find_event(is_bluetooth, event, sizeof(event)) ||
        !read_attribute(event, "uniq", address, sizeof(address)) || *address == '\0') {
        return false;
    }
    puts(address);
    return true;
}
