#ifndef SNUB_SETTINGS_H
#define SNUB_SETTINGS_H

#include "filter.h"

#include <stdbool.h>
#include <stdio.h>

struct settings {
    struct filter_config filter;
    bool verbose;
};

void settings_print_options(FILE *stream);

bool settings_load(struct settings *settings);

bool settings_set_option(struct settings *settings,
                         const char *option,
                         const char *value);

#endif
