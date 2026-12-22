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
bool sulfur_embed_module_policy_active(const sulfur_embed_configuration *config);
bool sulfur_embed_module_allowed(const sulfur_embed_configuration *config, const char *name);
sulfur_status sulfur_embed_value_own_context(sulfur_embed_context *context,
    sulfur_embed_value *value, sulfur_embed_release_function release, void *user);
/* A running budget for one structured value operation, such as a language adapter converting a
 * value tree. Charge each node before allocating for it: depth is the node's nesting level,
 * items the child slots it allocates and bytes the storage it holds. INVALID_RANGE on excess. */
typedef struct sulfur_embed_value_budget {
    sulfur_embed_value_limits limits;
    size_t nodes, bytes;
} sulfur_embed_value_budget;
void sulfur_embed_value_budget_start(sulfur_embed_value_budget *budget, const sulfur_embed_context *context);
sulfur_status sulfur_embed_value_budget_charge(sulfur_embed_value_budget *budget, size_t depth, size_t items,
    size_t bytes);
sulfur_status sulfur_embed_value_budget_bytes(sulfur_embed_value_budget *budget, size_t bytes);
sulfur_status sulfur_embed_value_budget_items(sulfur_embed_value_budget *budget, size_t count, size_t item_size);
/* Doubles an explicit traversal stack. frames starts as inline_frames, which is copied out on the first growth;
 * free *frames afterwards when it no longer equals inline_frames. */
bool sulfur_embed_value_frames_grow(void **frames, size_t *capacity, size_t frame_size, void *inline_frames);
void *sulfur_embed_value_owner_data(const sulfur_embed_value *value, sulfur_embed_context *context,
                                     sulfur_embed_release_function release);

#endif
