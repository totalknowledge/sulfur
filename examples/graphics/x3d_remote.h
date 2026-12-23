#ifndef SULFUR_EXAMPLE_X3D_REMOTE_H
#define SULFUR_EXAMPLE_X3D_REMOTE_H

#include <sulfur/format/scene_document.h>
#include <sulfur/network.h>

#define X3D_EXAMPLES_HTTP2 \
    "https://sourceforge.net/p/x3d/code/HEAD/tree/www.web3d.org/x3d/content/examples/"

typedef struct x3d_remote_scene {
    sulfur_http_configuration http;
    bool (*cancelled)(void *user);
    bool disable_scripts;
    void *cancel_user;
    uint64_t deadline_ms;
    const char *label;
    sulfur_scene_document_diagnostic diagnostic;
    sulfur_scene_document *document;
} x3d_remote_scene;

void x3d_remote_http_config(sulfur_http_configuration *config);
sulfur_status x3d_remote_open(x3d_remote_scene *scene, const char *url);
void x3d_remote_close(x3d_remote_scene *scene);

#endif
