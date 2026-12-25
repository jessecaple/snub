#ifndef SNUB_CONTROLLER_H
#define SNUB_CONTROLLER_H

#include <stdbool.h>
#include <stddef.h>

int controller_open(const char *path);

int controller_find(char *path, size_t size, bool wait);

bool controller_print_bluetooth_address(void);

#endif
