#ifndef SULFUR_EXAMPLE_X3D_REMOTE_H
#define SULFUR_EXAMPLE_X3D_REMOTE_H

#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/network.h>

struct gallery_resource_location;

typedef struct x3d_remote_scene {
    sulfur_http_config http;
    bool (*cancelled)(void *user);
    bool disable_scripts;
    void *cancel_user;
    unsigned external_requests;
    size_t external_bytes;
    struct gallery_resource_location *resources;
    uint64_t deadline_ms;
    const char *label;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
} x3d_remote_scene;

void x3d_remote_http_config(sulfur_http_config *config);
sulfur_status x3d_remote_open(x3d_remote_scene *scene, const char *url);
sulfur_status x3d_remote_load_inline(x3d_remote_scene *scene,sulfur_x3d_inline_job *job);
void x3d_remote_close(x3d_remote_scene *scene);

#endif
