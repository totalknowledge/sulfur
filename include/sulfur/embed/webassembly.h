#ifndef SULFUR_EMBED_WEBASSEMBLY_H
#define SULFUR_EMBED_WEBASSEMBLY_H

#include <sulfur/embed/binding.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_webassembly_configuration {
    uint32_t stack_bytes, memory_pages, instruction_limit;
} sulfur_embed_webassembly_configuration;

const sulfur_embed_adapter *sulfur_embed_webassembly_adapter(void);
sulfur_status sulfur_embed_webassembly_register_import(sulfur_embed_context *context,
    const sulfur_embed_binding *binding, const char *signature);
sulfur_status sulfur_embed_webassembly_read_memory(sulfur_embed_context *context, uint32_t offset,
    void *data, size_t size);
sulfur_status sulfur_embed_webassembly_write_memory(sulfur_embed_context *context, uint32_t offset,
    const void *data, size_t size);

#ifdef __cplusplus
}
#endif
#endif
