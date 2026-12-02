#ifndef SULFUR_EMBED_PYTHON_H
#define SULFUR_EMBED_PYTHON_H

#include <sulfur/embed.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_python_config {
    const char *home;
    bool allow_threads;
    bool skip_site;
} sulfur_embed_python_config;

/* Pass sulfur_embed_python_config through adapter_config. Home controls first
 * process initialization. Each context owns a subinterpreter. The borrowed
 * native handle is its detached PyThreadState; attach it before using Python APIs.
 * Interruption is cooperative and observes Python trace events. */
const sulfur_embed_adapter *sulfur_embed_python_adapter(void);
/* Optional shutdown for a process initialized by this adapter. Call on the
 * initialization thread after destroying all contexts and stopping other clients. */
sulfur_status sulfur_embed_python_finalize(void);

#ifdef __cplusplus
}
#endif

#endif
