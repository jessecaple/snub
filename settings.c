#define _GNU_SOURCE

#include "settings.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct number_setting {
    const char *key;
    const char *option;
    const char *help;
    size_t offset;
};

#define NUMBER(key, option, field, help) \
    {key, option, help, offsetof(struct filter_config, field)}

static const struct number_setting numbers[] = {
    NUMBER("DEADZONE_PERCENT", "deadzone-percent", deadzone_percent,
           "Center deadzone"),
    NUMBER("STRONG_PERCENT", "strong-percent", strong_percent,
           "Deflection that arms snapback detection"),
    NUMBER("CROSSING_PERCENT", "crossing-percent", crossing_percent,
           "Jump in one sample that counts as a fast crossing"),
    NUMBER("COMMIT_PERCENT", "commit-percent", commit_percent,
           "Rebound size that passes immediately"),
    NUMBER("GATE_MS", "gate-ms", gate_ms,
           "Confirmation time for slower reversals"),
    NUMBER("CROSSING_WINDOW_MS", "crossing-window-ms", crossing_window_ms,
           "Max time between samples for a fast crossing"),
    NUMBER("NEUTRAL_RESET_MS", "neutral-reset-ms", neutral_reset_ms,
           "Time at center that disarms detection"),
    NUMBER("SNAP_PARTIAL_MS", "snap-partial-ms", snap_partial_ms,
           "Hold time before a steady partial reversal passes"),
    NUMBER("SNAP_HARD_MS", "snap-hard-ms", snap_hard_ms,
           "Max hold time for a suspected snapback"),
};

#define NUMBER_COUNT (sizeof(numbers) / sizeof(numbers[0]))
#define VERBOSE_KEY "VERBOSE"

static double *number_field(struct filter_config *config,
                            const struct number_setting *number)
{
    return (double *)((char *)config + number->offset);
}

static bool set_number(struct settings *settings,
                       const struct number_setting *number,
                       const char *text)
{
    char *end = NULL;
    errno = 0;
    double parsed = strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0' || !isfinite(parsed)) {
        return false;
    }
    *number_field(&settings->filter, number) = parsed;
    return true;
}

static const struct number_setting *find_number(const char *key)
{
    for (size_t i = 0; i < NUMBER_COUNT; i++) {
        if (strcmp(key, numbers[i].key) == 0) {
            return &numbers[i];
        }
    }
    return NULL;
}

static bool is_key(const char *key)
{
    return strcmp(key, VERBOSE_KEY) == 0 || find_number(key) != NULL;
}

static bool set_key(struct settings *settings, const char *key, const char *value)
{
    if (strcmp(key, VERBOSE_KEY) == 0) {
        settings->verbose = strcmp(value, "0") != 0;
        return true;
    }
    return set_number(settings, find_number(key), value);
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text)) {
        text++;
    }
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        end--;
    }
    *end = '\0';
    return text;
}

static char *unquote(char *text)
{
    size_t length = strlen(text);
    if (length >= 2 && (*text == '"' || *text == '\'') &&
        text[length - 1] == *text) {
        text[length - 1] = '\0';
        return text + 1;
    }
    return text;
}

static bool load_line(struct settings *settings,
                      char *line,
                      const char *path,
                      int line_number)
{
    line[strcspn(line, "#")] = '\0';
    char *key = trim(line);
    if (*key == '\0') {
        return true;
    }
    char *equals = strchr(key, '=');
    if (equals == NULL) {
        fprintf(stderr, "%s:%d: expected KEY=VALUE\n", path, line_number);
        return false;
    }
    *equals = '\0';
    key = trim(key);
    char *value = unquote(trim(equals + 1));
    if (!is_key(key)) {
        fprintf(stderr, "%s:%d: unknown setting %s\n", path, line_number, key);
        return false;
    }
    if (*value != '\0' && !set_key(settings, key, value)) {
        fprintf(stderr, "%s:%d: invalid number '%s'\n", path, line_number, value);
        return false;
    }
    return true;
}

static bool config_path(char *path, size_t size)
{
    const char *explicit_path = getenv("SNUB_CONFIG");
    const char *config_home = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    int length;
    if (explicit_path && *explicit_path) {
        length = snprintf(path, size, "%s", explicit_path);
    } else if (config_home && *config_home) {
        length = snprintf(path, size, "%s/snub/snub.conf", config_home);
    } else if (home && *home) {
        length = snprintf(path, size, "%s/.config/snub/snub.conf", home);
    } else {
        return false;
    }
    return length > 0 && (size_t)length < size;
}

static bool load_file(struct settings *settings)
{
    char path[PATH_MAX];
    if (!config_path(path, sizeof(path))) {
        return true;
    }
    FILE *file = fopen(path, "re");
    if (file == NULL) {
        if (errno == ENOENT) {
            return true;
        }
        perror(path);
        return false;
    }
    char *line = NULL;
    size_t capacity = 0;
    bool valid = true;
    for (int number = 1; valid && getline(&line, &capacity, file) >= 0; number++) {
        valid = load_line(settings, line, path, number);
    }
    free(line);
    fclose(file);
    return valid;
}

static bool load_environment_key(struct settings *settings, const char *key)
{
    const char *value = getenv(key);
    if (value == NULL || *value == '\0' || set_key(settings, key, value)) {
        return true;
    }
    fprintf(stderr, "%s: invalid number '%s'\n", key, value);
    return false;
}

bool settings_load(struct settings *settings)
{
    filter_config_defaults(&settings->filter);
    settings->verbose = isatty(STDERR_FILENO);
    if (!load_file(settings) || !load_environment_key(settings, VERBOSE_KEY)) {
        return false;
    }
    for (size_t i = 0; i < NUMBER_COUNT; i++) {
        if (!load_environment_key(settings, numbers[i].key)) {
            return false;
        }
    }
    return true;
}

bool settings_set_option(struct settings *settings,
                         const char *option,
                         const char *value)
{
    for (size_t i = 0; i < NUMBER_COUNT; i++) {
        if (strcmp(option, numbers[i].option) == 0) {
            if (value && set_number(settings, &numbers[i], value)) {
                return true;
            }
            fprintf(stderr, "--%s: invalid number '%s'\n", option, value ? value : "");
            return false;
        }
    }
    fprintf(stderr, "Unknown option --%s\n", option);
    return false;
}

void settings_print_options(FILE *stream)
{
    struct filter_config defaults;
    filter_config_defaults(&defaults);
    for (size_t i = 0; i < NUMBER_COUNT; i++) {
        char option[32];
        snprintf(option, sizeof(option), "--%s N", numbers[i].option);
        fprintf(stream, "  %-24s%s (%g)\n", option, numbers[i].help,
                *number_field(&defaults, &numbers[i]));
    }
}
