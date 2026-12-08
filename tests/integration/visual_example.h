#ifndef SULFUR_VISUAL_EXAMPLE_H
#define SULFUR_VISUAL_EXAMPLE_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline bool sulfur_example_parse_frames(const char *text, uint32_t *frames)
{
    if (text == NULL || text[0] < '0' || text[0] > '9') {
        return false;
    }
    char *end;
    errno = 0;
    const unsigned long value = strtoul(text, &end, 10);
    if (errno == ERANGE || *end != '\0' || value == 0UL || value > UINT32_MAX) {
        return false;
    }
    *frames = (uint32_t)value;
    return true;
}

static inline bool sulfur_example_frame_options(int argc, char **argv, uint32_t *frames)
{
    *frames = 0U;
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "--window") == 0)) {
        return true;
    }
    if (argc == 2 && strcmp(argv[1], "--once") == 0) {
        *frames = 1U;
        return true;
    }
    return argc == 3 && strcmp(argv[1], "--frames") == 0 && sulfur_example_parse_frames(argv[2], frames);
}

static inline uint64_t sulfur_example_framebuffer_hash(uint64_t hash, const uint8_t *rgba, size_t bytes)
{
    for (size_t i = 0; i < bytes; i += 4) {
        const uint32_t pixel = (uint32_t)rgba[i] << 16 | (uint32_t)rgba[i + 1] << 8 | rgba[i + 2];
        hash = (hash ^ pixel) * UINT64_C(1099511628211);
    }
    return hash;
}

#endif
