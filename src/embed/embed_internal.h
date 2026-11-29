#ifndef SULFUR_EMBED_INTERNAL_H
#define SULFUR_EMBED_INTERNAL_H

#include <sulfur/embed.h>

#include <threads.h>

typedef struct sulfur_embed_attachment {
    struct sulfur_embed_attachment *next;
    void (*detach)(struct sulfur_embed_attachment *attachment);
} sulfur_embed_attachment;

struct sulfur_embed_context {
    const sulfur_embed_adapter *adapter;
    sulfur_embed_config config;
    void *state;
    thrd_t owner;
    bool initialized;
    bool destroying;
    unsigned int execution_depth;
    unsigned int dispatch_depth;
    size_t references;
    uint64_t next_attachment;
    sulfur_embed_attachment *attachments;
    sulfur_embed_diagnostic diagnostic;
};

#endif
