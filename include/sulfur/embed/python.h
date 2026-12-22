#ifndef SULFUR_EMBED_PYTHON_H
#define SULFUR_EMBED_PYTHON_H

#include <sulfur/embed.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_python_configuration {
    const char *home;
    bool allow_threads;
    bool skip_site;
} sulfur_embed_python_configuration;

const sulfur_embed_adapter *sulfur_embed_python_adapter(void);
sulfur_status sulfur_embed_python_finalize(void);

#ifdef __cplusplus
}
#endif

#endif
