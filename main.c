#define _GNU_SOURCE

#include "bridge.h"
#include "controller.h"

#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *stream, const char *program)
{
    fprintf(stream,
            "Usage: %s [options] [/dev/input/eventN]\n"
            "\n"
            "  /dev/input/eventN       Device path; defaults to the first Elite Series 2\n"
            "\n"
            "Options (defaults in parentheses):\n", program);
    settings_print_options(stream);
    fprintf(stream,
            "  --wait                  Wait for a controller to connect instead of exiting\n"
            "  --verbose               Print a line for each filter decision\n"
            "  --bluetooth-address     Print the Bluetooth controller address and exit\n"
            "  --help                  Show this help and exit\n");
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout, argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "--bluetooth-address") == 0) {
            return controller_print_bluetooth_address() ? 0 : 1;
        }
    }

    struct settings settings;
    if (!settings_load(&settings)) {
        return 2;
    }

    bool wait = false;
    char path[PATH_MAX] = "";
    for (int i = 1; i < argc; i++) {
        const char *argument = argv[i];
        if (strcmp(argument, "--wait") == 0) {
            wait = true;
        } else if (strcmp(argument, "--verbose") == 0 || strcmp(argument, "-v") == 0) {
            settings.verbose = true;
        } else if (strncmp(argument, "--", 2) == 0) {
            char *option = argv[i] + 2;
            char *value = strchr(option, '=');
            if (value) {
                *value++ = '\0';
            } else {
                value = argv[++i];
            }
            if (!settings_set_option(&settings, option, value)) {
                return 2;
            }
        } else if (*argument != '-' && *path == '\0' && strlen(argument) < sizeof(path)) {
            strcpy(path, argument);
        } else {
            usage(stderr, argv[0]);
            return 2;
        }
    }

    const char *problem = filter_config_problem(&settings.filter);
    if (problem) {
        fprintf(stderr, "%s: invalid settings: %s\n", argv[0], problem);
        return 2;
    }

    int input_fd = *path ? controller_open(path)
                         : controller_find(path, sizeof(path), wait);
    if (input_fd < 0) {
        return 1;
    }
    bool succeeded = bridge_run(input_fd, path, &settings);
    close(input_fd);
    return succeeded ? EXIT_SUCCESS : EXIT_FAILURE;
}
