#ifndef SNUB_BRIDGE_H
#define SNUB_BRIDGE_H

#include "settings.h"

#include <stdbool.h>

#define VIRTUAL_DEVICE_NAME "Filtered Xbox Elite Series 2"

bool bridge_run(int input_fd, const char *path, const struct settings *settings);

#endif
