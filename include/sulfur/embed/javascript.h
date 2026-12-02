#ifndef SULFUR_EMBED_JAVASCRIPT_H
#define SULFUR_EMBED_JAVASCRIPT_H

#include <sulfur/embed.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_javascript_config {
    size_t stack_limit_bytes;
} sulfur_embed_javascript_config;

/* The native handle is a borrowed JSContext. Load only trusted QuickJS bytecode
 * produced by the same engine version. Script imports resolve loaded modules. */
const sulfur_embed_adapter *sulfur_embed_javascript_adapter(void);

#ifdef __cplusplus
}
#endif

#endif
