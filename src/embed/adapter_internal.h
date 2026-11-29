#ifndef SULFUR_EMBED_ADAPTER_INTERNAL_H
#define SULFUR_EMBED_ADAPTER_INTERNAL_H

#include <sulfur/embed.h>

sulfur_status sulfur_embed_read_source(const char *path, char **source, size_t *size,
                                        sulfur_embed_diagnostic *diagnostic);
char *sulfur_embed_copy_source(const char *source, size_t size);
uint64_t sulfur_embed_monotonic_ns(void);
sulfur_status sulfur_embed_value_own_context(sulfur_embed_context *context,
    sulfur_embed_value *value, sulfur_embed_release_fn release, void *user);
void *sulfur_embed_value_owner_data(const sulfur_embed_value *value, sulfur_embed_context *context,
                                     sulfur_embed_release_fn release);

#endif
