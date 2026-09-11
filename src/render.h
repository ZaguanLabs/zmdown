#ifndef ZMDOWN_RENDER_H
#define ZMDOWN_RENDER_H

#include <stddef.h>

#define ZMDOWN_VERSION "0.1.0-dev"
#define ZMDOWN_INPUT_LIMIT (4u * 1024u * 1024u)
#define ZMDOWN_OUTPUT_LIMIT (32u * 1024u * 1024u)

struct zmd_options {
    unsigned width; /* 1..4096 terminal cells */
    int color;      /* emit SGR styling */
    int gfm;        /* tables, task lists, strikethrough, permissive autolinks */
    int links;      /* include link destinations */
};

/* On failure, output is NULL. On success the caller owns malloc'd output.
 * Text is UTF-8; invalid bytes and terminal control characters are made visible.
 * No terminal state, shell state, subprocesses, or global renderer state. */
int zmd_render(const char *input, size_t length, const struct zmd_options *options,
               char **output, size_t *output_length, const char **error);

#endif
