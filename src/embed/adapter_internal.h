#ifndef SULFUR_EMBED_ADAPTER_INTERNAL_H
#define SULFUR_EMBED_ADAPTER_INTERNAL_H

#include <sulfur/embed.h>

const sulfur_embed_adapter *sulfur_embed_available_adapter(const char *language,
    sulfur_embed_diagnostic *diagnostic);
bool sulfur_embed_source_suffix(const char *location, const char *suffix);

sulfur_status sulfur_embed_read_source(const char *path, char **source, size_t *size,
                                        sulfur_embed_diagnostic *diagnostic);
char *sulfur_embed_copy_source(const char *source, size_t size);
uint64_t sulfur_embed_monotonic_ns(void);
bool sulfur_embed_module_policy_active(const sulfur_embed_config *config);
bool sulfur_embed_module_allowed(const sulfur_embed_config *config, const char *name);
sulfur_status sulfur_embed_value_own_context(sulfur_embed_context *context,
    sulfur_embed_value *value, sulfur_embed_release_fn release, void *user);
void *sulfur_embed_value_owner_data(const sulfur_embed_value *value, sulfur_embed_context *context,
                                     sulfur_embed_release_fn release);

#endif
