#ifndef SULFUR_X3D_SCRIPT_INTERNAL_H
#define SULFUR_X3D_SCRIPT_INTERNAL_H

#include <sulfur/embed/sandbox.h>
#include <sulfur/format/x3d_static_scene.h>

typedef struct x3d_script x3d_script;
typedef struct x3d_script_source {
    struct x3d_script_source *next;
    char *code, *file, *origin;
    bool external;
} x3d_script_source;
typedef sulfur_status (*x3d_script_emit)(void *user, uint32_t node, const char *field,
    const sulfur_embed_value *value, double time);
typedef void (*x3d_script_report)(void *user, uint32_t node, sulfur_x3d_diagnostic_kind kind,
    const char *field, const char *source, const char *detail,const char *callback,const char *stack,double timestamp,
    bool recovered);

sulfur_status x3d_script_create(const sulfur_x3d_script_configuration *config, const x3d_script_source *source,
    const char *document_origin, sulfur_x3d_script_permission_function allow_script, void *permission_user,
    const sulfur_embed_value *fields, const sulfur_embed_binding *binding, sulfur_embed_sandbox_broker *broker,
    sulfur_event_context *events, uint32_t node, double initialization_time, x3d_script **script);
double x3d_script_timestamp(const x3d_script *script);
void x3d_script_destroy(x3d_script *script);
sulfur_status x3d_script_get_state(const x3d_script *script, const sulfur_embed_value **state);
sulfur_status x3d_script_set_state(x3d_script *script, const sulfur_embed_value *state);
void x3d_script_shutdown(x3d_script *script, double timestamp);
bool x3d_script_pending(const x3d_script *script);
double x3d_script_cascade_time(const x3d_script *script);
uint64_t x3d_script_input_order(const x3d_script *script, double time);
bool x3d_script_ordinary_pending(const x3d_script *script, double time);
bool x3d_script_preparing(const x3d_script *script);
bool x3d_script_initializing(const x3d_script *script);
bool x3d_script_available(const x3d_script *script);
bool x3d_script_in_shutdown(const x3d_script *script);
bool x3d_script_request_prepare(x3d_script *script, double time);
bool x3d_script_prepares(const x3d_script *script);
sulfur_status x3d_script_input(x3d_script *script, const char *name, const sulfur_embed_value *value, double time,uint64_t order);
void x3d_script_pump(x3d_script *script, double cascade_time, uint64_t input_order, bool allow_processed,
    x3d_script_emit emit, x3d_script_report report, void *user);

#endif
