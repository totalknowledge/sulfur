#define _GNU_SOURCE
#include "x3d_internal.h"

struct x3d_script_access {
    sulfur_x3d_runtime *runtime;
    sulfur_embed_sandbox_broker *broker;
    uint32_t script;
    /* Tables grow with use. The policy's resource budget bounds the broker handles that references and created
     * nodes hold and the ROUTEs a Script adds; created node i has identity UINT64_MAX-i. */
    uint32_t *references;
    sulfur_embed_value *reference_tokens;
    size_t count, reference_capacity;
    uint32_t *created, *parent;
    size_t created_capacity;
    sulfur_event_connection *routes;
    size_t route_count, route_capacity, resources;
    size_t console_bytes;
    bool direct, hierarchy;
};

static bool script_grow(void **items,size_t *capacity,size_t item_size,size_t needed)
{
    if (needed <= *capacity) return true;
    size_t next = *capacity != 0 ? *capacity : 4;
    while (next < needed) {
        if (next > SIZE_MAX/2/item_size) return false;
        next *= 2;
    }
    void *grown = realloc(*items,next*item_size);
    if (grown == NULL) return false;
    *items = grown;
    *capacity = next;
    return true;
}

static bool script_add_reference(struct x3d_script_access *access,uint32_t node)
{
    size_t capacity = access->reference_capacity;
    if (!script_grow((void **)&access->references,&capacity,sizeof(*access->references),access->count+1)) return false;
    size_t token_capacity = access->reference_capacity;
    if (!script_grow((void **)&access->reference_tokens,&token_capacity,sizeof(*access->reference_tokens),
        access->count+1)) return false;
    access->reference_capacity = capacity < token_capacity ? capacity : token_capacity;
    access->reference_tokens[access->count] = (sulfur_embed_value){0};
    access->references[access->count++] = node;
    return true;
}

static uint64_t script_token_id(const struct x3d_script_access *access,const sulfur_embed_value *value);

void x3d_internal_release_script_sources(x3d_script_source *source)
{
    while (source != NULL) {
        x3d_script_source *next = source->next;
        free(source->code);
        free(source->file);
        free(source->origin);
        free(source);
        source = next;
    }
}

const char *x3d_internal_inline_ecmascript(const char *url)
{
    while (isspace((unsigned char)*url)) ++url;
    static const char *const prefixes[] = {"ecmascript:","javascript:","vrmlscript:"};
    for (size_t i = 0; i < sizeof(prefixes)/sizeof(*prefixes); ++i) {
        const size_t length = strlen(prefixes[i]);
        if (strncasecmp(url,prefixes[i],length) == 0) return url+length;
    }
    return NULL;
}

bool x3d_internal_other_script_language(const char *url)
{
    while (isspace((unsigned char)*url)) ++url;
    const char *const schemes[] = {"java:","python:","wasm:","scheme:"};
    for (size_t i = 0; i < sizeof(schemes)/sizeof(*schemes); ++i)
        if (strncasecmp(url,schemes[i],strlen(schemes[i])) == 0) return true;
    const size_t length = strcspn(url,"?#");
    const char *const suffixes[] = {".class",".jar",".java",".py",".wasm",".scm"};
    for (size_t i = 0; i < sizeof(suffixes)/sizeof(*suffixes); ++i) {
        const size_t suffix = strlen(suffixes[i]);
        if (length >= suffix && strncasecmp(url+length-suffix,suffixes[i],suffix) == 0) return true;
    }
    return false;
}

sulfur_status x3d_internal_copy_script_source(size_t *retained,x3d_script_source **slot,
    const char *body,size_t length,const char *name,bool external,const char *origin)
{
    const size_t origin_bytes = origin != NULL ? strlen(origin)+1 : 0;
    if (origin_bytes > MAX_SCRIPT_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    const size_t bytes = length+strlen(name)+2+sizeof(x3d_script_source)+origin_bytes;
    if (length > MAX_SCRIPT_SOURCE || bytes > MAX_SCRIPT_BYTES-*retained) return SULFUR_STATUS_INVALID_RANGE;
    x3d_script_source *script = calloc(1,sizeof(*script));
    if (script == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    script->code = strndup(body,length);
    script->file = strdup(name);
    script->external = external;
    script->origin = origin != NULL ? strdup(origin) : NULL;
    if (script->code == NULL || script->file == NULL || (origin != NULL && script->origin == NULL)) {
        free(script->code);
        free(script->file);
        free(script->origin);
        free(script);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *slot = script;
    *retained += bytes;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_prepare_script_source(struct conversion *conversion, const sulfur_x3d_node *source,
    struct x3d_route_node *record)
{
    const sulfur_x3d_field *urls = sulfur_x3d_find_field(conversion->document,source->id,"url");
    const char *document = x3d_document_node_source(conversion->document,source->id);
    const char *base = document != NULL && strlen(document) < 1024 ? document : "X3D Script";
    record->script_document = conversion->document;
    record->script_load = record->major < 4 || x3d_internal_document_boolean(conversion,source,"load");
    if (!record->script_load && urls != NULL && urls->count != 0) return SULFUR_STATUS_SUCCESS;
    x3d_script_source **next = &record->script_source;
    sulfur_x3d_document_diagnostic attempts[8];
    size_t attempt_count = 0;
    size_t kept = 0;
    bool other_language = false;
    sulfur_status retrieval = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; urls != NULL && i < urls->count && kept < 8; ++i) {
        const char *reference = urls->value.strings[i];
        const char *body = x3d_internal_inline_ecmascript(reference);
        const bool external = body == NULL;
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        const char *name = base;
        size_t length = body != NULL ? strlen(body) : 0;
        if (body == NULL && x3d_internal_other_script_language(reference)) {
            other_language = true;
            if (attempt_count < sizeof(attempts)/sizeof(*attempts)) {
                sulfur_x3d_document_diagnostic *attempt = &attempts[attempt_count++];
                x3d_internal_conversion_diagnostic(attempt,SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE,source,"url",
                    "Skipped an unsupported Script language");
                x3d_internal_diagnostic_source_at(attempt,conversion->document,source);
                x3d_internal_resource_diagnostic_url(attempt,&location,reference);
            }
            continue;
        }
        if (body == NULL && *reference != '\0' && strpbrk(reference,"\r\n") == NULL) {
            const sulfur_status status = x3d_internal_composition_resource(conversion,source,i,MAX_SCRIPT_SOURCE,&resource,&location);
            if (status != SULFUR_STATUS_SUCCESS) retrieval = status;
            if (status == SULFUR_STATUS_SUCCESS && resource.data != NULL && resource.size <= MAX_SCRIPT_SOURCE &&
                memchr(resource.data,0,resource.size) == NULL) {
                body = resource.data;
                length = resource.size;
                name = location.effective != NULL ? location.effective :
                    location.resolved != NULL ? location.resolved : reference;
            }
        }
        sulfur_status copied = SULFUR_STATUS_SUCCESS;
        if (body != NULL && length <= MAX_SCRIPT_SOURCE)
            copied = x3d_internal_copy_script_source(&conversion->composition->script_bytes,next,body,length,strlen(name) < 1024 ? name : base,
                external,location.effective != NULL ? location.effective : location.resolved);
        if ((body == NULL || copied != SULFUR_STATUS_SUCCESS) && *reference != '\0' &&
            attempt_count < sizeof(attempts)/sizeof(*attempts)) {
            sulfur_x3d_document_diagnostic *attempt = &attempts[attempt_count++];
            const bool failed_retrieval = location.failure_reason[0] != '\0' || resource.data == NULL;
            x3d_internal_conversion_diagnostic(attempt,copied == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                failed_retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,
                source,"url",location.failure_reason[0] != '\0' ? location.failure_reason :
                    failed_retrieval ? "Script source could not be retrieved" : "Invalid or oversized ECMAScript source");
            x3d_internal_diagnostic_source_at(attempt,conversion->document,source);
            x3d_internal_resource_diagnostic_url(attempt,&location,reference);
        }
        if (resource.release != NULL) resource.release(resource.data,resource.user);
        if (copied == SULFUR_STATUS_ALLOCATION_FAILED) return copied;
        if (*next != NULL) {
            ++kept;
            next = &(*next)->next;
        }
    }
    if (source->text != NULL && strspn(source->text," \t\r\n") != strlen(source->text) &&
        strlen(source->text) <= MAX_SCRIPT_SOURCE) {
        const char *body = x3d_internal_inline_ecmascript(source->text);
        if (body == NULL) body = source->text;
        const sulfur_status status = x3d_internal_copy_script_source(&conversion->composition->script_bytes,next,body,strlen(body),base,false,NULL);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
    }
    for (size_t i = 0; i < attempt_count; ++i) {
        attempts[i].recovered = record->script_source != NULL;
        x3d_internal_record_diagnostic(conversion->model,&attempts[i]);
    }
    if (record->script_source != NULL) return SULFUR_STATUS_SUCCESS;
    if (retrieval != SULFUR_STATUS_SUCCESS)
        x3d_internal_conversion_warning(conversion,source,"url","Could not retrieve any ECMAScript URL alternative",
            SULFUR_X3D_DIAGNOSTIC_IO, false);
    else x3d_internal_conversion_warning(conversion,source,"url",other_language ?
        "Script uses an unsupported language" : "Script has no available ECMAScript source",
        other_language ? SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE : SULFUR_X3D_DIAGNOSTIC_FIELD, false);
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_x3d_node *script_reference(const sulfur_x3d_document *document,const sulfur_x3d_node *source,
    const sulfur_x3d_node *child)
{
    const sulfur_x3d_node *target = child->use != NULL ? sulfur_x3d_get_node(document,child->use_target) : child;
    return target != NULL && x3d_document_name_scope(document,target->id) == x3d_document_name_scope(document,source->id) ?
        target : NULL;
}

static bool script_direct_output(const sulfur_x3d_document *document,const sulfur_x3d_node *source)
{
    const sulfur_x3d_field *direct = sulfur_x3d_find_field(document,source->id,"directOutput");
    return direct != NULL && direct->value.boolean;
}

static bool script_readable_node(enum x3d_route_node_kind kind,const struct x3d_binding *binding)
{
    if (kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL) return true;
    if (kind == ROUTE_INTERPOLATOR) return binding->interpolator != NULL;
    return binding->published.definition != UINT32_MAX &&
        (kind == ROUTE_TRANSFORM || kind == ROUTE_GROUP || kind == ROUTE_SWITCH);
}

static sulfur_status prepare_script_node(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *target)
{
    const struct x3d_binding *binding = &scope->model->bindings[target->id];
    const enum x3d_route_node_kind kind = x3d_internal_route_node_kind(target);
    if (!script_readable_node(kind,binding)) return SULFUR_STATUS_SUCCESS;
    size_t count;
    const sulfur_x3d_field_definition *fields = sulfur_x3d_get_field_definitions(target->type,&count);
    uint32_t ready;
    sulfur_status status = x3d_internal_prepare_route_field(conversion,scope,target,kind,NULL,&ready);
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (x3d_internal_route_field_supported(kind,&fields[i]) && fields[i].access != SULFUR_X3D_INITIALIZE_ONLY)
            status = x3d_internal_prepare_route_field(conversion,scope,target,kind,&fields[i],&ready);
    }
    return status;
}

sulfur_status x3d_internal_prepare_script_references(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *source)
{
    const bool direct = script_direct_output(scope->document,source);
    for (const sulfur_x3d_node *field = sulfur_x3d_get_node(scope->document,source->first_child); field != NULL;
        field = sulfur_x3d_get_node(scope->document,field->next_sibling)) {
        if (strcmp(field->type,"field") != 0) continue;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(scope->document,field->first_child); child != NULL;
            child = sulfur_x3d_get_node(scope->document,child->next_sibling)) {
            const sulfur_x3d_node *target = script_reference(scope->document,source,child);
            if (target == NULL) continue;
            sulfur_status status = prepare_script_node(conversion,scope,target);
            if (status == SULFUR_STATUS_SUCCESS && direct) {
                for (const sulfur_x3d_node *nested = sulfur_x3d_get_node(scope->document,target->first_child);
                    nested != NULL && status == SULFUR_STATUS_SUCCESS;
                    nested = sulfur_x3d_get_node(scope->document,nested->next_sibling)) {
                    const sulfur_x3d_node *inner = script_reference(scope->document,source,nested);
                    if (inner != NULL) status = prepare_script_node(conversion,scope,inner);
                }
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void x3d_internal_report_script(void *user,uint32_t index,sulfur_x3d_diagnostic_kind kind,
    const char *field,const char *source,const char *reason)
{
    sulfur_x3d_runtime *runtime = user;
    x3d_internal_runtime_diagnostic(runtime,index,kind,field,source,reason);
    snprintf(runtime->root->script_error,sizeof(runtime->root->script_error),"Script %.155s %.155s",
        source != NULL ? source : "",reason);
}

static void report_script_result(void *user,uint32_t index,sulfur_x3d_diagnostic_kind kind,const char *field,
    const char *source,const char *reason,const char *callback,const char *stack,double timestamp,bool recovered)
{
    sulfur_x3d_runtime *runtime = user;
    sulfur_x3d_document_diagnostic diagnostic = x3d_internal_runtime_diagnostic_value(runtime,index,kind,field,source,reason);
    if (callback != NULL) snprintf(diagnostic.callback,sizeof(diagnostic.callback),"%s",callback);
    if (stack != NULL) snprintf(diagnostic.stack,sizeof(diagnostic.stack),"%s",stack);
    diagnostic.timestamp = timestamp;
    diagnostic.has_timestamp = true;
    diagnostic.recovered = recovered;
    x3d_internal_record_runtime_diagnostic(runtime->root,&diagnostic);
    if (!recovered)
        snprintf(runtime->root->script_error,sizeof(runtime->root->script_error),"Script %.155s %.155s",
            source != NULL ? source : "",reason);
}

/* Field conversions allocate for the field's actual size. The script's value budget applies when the value is
 * sent to the worker. */
static sulfur_status script_numbers(const double *numbers,size_t count,unsigned tuple,bool multiple,bool integral,
    bool boolean,sulfur_embed_value *value)
{
    if (tuple == 0 || count%tuple != 0 || (!multiple && count != tuple))
        return SULFUR_STATUS_INVALID_RANGE;
    const bool rows_needed = multiple && tuple > 1;
    sulfur_embed_value *elements = calloc(count != 0 ? count : 1,sizeof(*elements));
    sulfur_embed_value *rows = rows_needed ? calloc(count/tuple != 0 ? count/tuple : 1,sizeof(*rows)) : NULL;
    sulfur_status status = elements == NULL || (rows_needed && rows == NULL) ?
        SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        if (integral && !boolean && !(numbers[i] >= INT32_MIN && numbers[i] <= INT32_MAX))
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        else elements[i] = boolean ? (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,.as.boolean = numbers[i] != 0} :
            integral ? (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = (int32_t)numbers[i]} :
            (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = numbers[i]};
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_embed_value *items = elements;
        size_t length = count;
        if (rows_needed) {
            length = count/tuple;
            for (size_t i = 0; i < length; ++i)
                rows[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {elements+i*tuple,tuple}};
            items = rows;
        }
        const sulfur_embed_value converted = !multiple && tuple == 1 ? elements[0] :
            (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {items,length}};
        status = sulfur_embed_value_retain(&converted,value);
    }
    free(rows);
    free(elements);
    return status;
}

static sulfur_embed_value embed_string(const char *text)
{
    return (sulfur_embed_value){.kind = SULFUR_EMBED_STRING,.as.string = {text,strlen(text)}};
}

static size_t script_image_size(const double *values,size_t available)
{
    if (available < 3) return 0;
    for (unsigned i = 0; i < 3; ++i)
        if (!(values[i] >= 0 && values[i] <= INT32_MAX) || trunc(values[i]) != values[i]) return 0;
    const size_t width = (size_t)values[0], height = (size_t)values[1];
    const unsigned components = (unsigned)values[2];
    if (components > 4 || ((width == 0 || height == 0 || components == 0) &&
        (width != 0 || height != 0 || components != 0)) || (height != 0 && width > (available-3)/height)) return 0;
    const size_t size = 3+width*height;
    const uint32_t max = components == 4 ? UINT32_MAX : (1U << (8U*components))-1U;
    for (size_t i = 3; i < size; ++i) {
        const double sample = values[i];
        if (!(sample >= INT32_MIN && sample <= UINT32_MAX) || trunc(sample) != sample ||
            (uint32_t)(int64_t)sample > max) return 0;
    }
    return size;
}

static sulfur_status script_images(const double *values,size_t count,bool multiple,sulfur_embed_value *out)
{
    sulfur_embed_value *samples = calloc(count != 0 ? count : 1,sizeof(*samples));
    sulfur_embed_value *images = calloc(count/3 != 0 ? count/3 : 1,sizeof(*images));
    sulfur_status status = samples == NULL || images == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    size_t at = 0, used = 0;
    while (status == SULFUR_STATUS_SUCCESS && at < count) {
        const size_t size = script_image_size(values+at,count-at);
        if (size == 0 || (!multiple && size != count)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (size_t i = 0; i < size; ++i)
            samples[at+i] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = (int64_t)values[at+i]};
        images[used++] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {samples+at,size}};
        at += size;
    }
    if (status == SULFUR_STATUS_SUCCESS && !multiple && used == 0) status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_embed_value result = multiple ? (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,
            .as.array = {images,used}} : images[0];
        status = sulfur_embed_value_retain(&result,out);
    }
    free(images);
    free(samples);
    return status;
}

sulfur_status x3d_internal_script_input_value(sulfur_x3d_field_type type,const struct x3d_event_value *payload,
    const struct x3d_script_access *access,sulfur_embed_value *value)
{
    if (type == SULFUR_X3D_SFSTRING) {
        const sulfur_embed_value text = embed_string(payload->text != NULL ? payload->text : "");
        return sulfur_embed_value_retain(&text,value);
    }
    if (type == SULFUR_X3D_MFSTRING) {
        sulfur_embed_value *strings = calloc(payload->count != 0 ? payload->count : 1,sizeof(*strings));
        if (strings == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        const char *at = payload->strings;
        for (size_t i = 0; i < payload->count; ++i) {
            strings[i] = embed_string(at);
            at += strings[i].as.string.size+1;
        }
        const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY,.as.array = {strings,payload->count}};
        const sulfur_status status = sulfur_embed_value_retain(&array,value);
        free(strings);
        return status;
    }
    if (type == SULFUR_X3D_SFIMAGE || type == SULFUR_X3D_MFIMAGE)
        return script_images(payload->values != NULL ? payload->values : payload->scalar,payload->count,
            type == SULFUR_X3D_MFIMAGE,value);
    if (type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE) {
        if ((payload->count != 0 && payload->nodes == NULL) || (type == SULFUR_X3D_SFNODE && payload->count > 1) ||
            payload->count > SIZE_MAX/sizeof(sulfur_embed_value)) return SULFUR_STATUS_INVALID_RANGE;
        sulfur_embed_value *tokens = calloc(payload->count != 0 ? payload->count : 1,sizeof(*tokens));
        if (tokens == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < payload->count; ++i) {
            if (payload->nodes[i] == UINT32_MAX) continue;
            size_t reference = 0;
            while (reference < access->count &&
                access->runtime->model->route_nodes[access->references[reference]].definition != payload->nodes[i]) ++reference;
            if (reference == access->count) status = SULFUR_STATUS_UNSUPPORTED;
            else tokens[i] = access->reference_tokens[reference];
        }
        const sulfur_embed_value list = {.kind = SULFUR_EMBED_ARRAY,.as.array = {tokens,payload->count}};
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_embed_value_retain(type == SULFUR_X3D_SFNODE ? &tokens[0] : &list,value);
        free(tokens);
        return status;
    }
    bool multiple,integral,color;
    const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
    const unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integral,&color);
    return script_numbers(payload->values != NULL ? payload->values : payload->scalar,payload->count,
        boolean ? 1 : tuple,boolean ? type == SULFUR_X3D_MFBOOL : multiple,integral,boolean,value);
}

static bool script_number(const sulfur_embed_value *value,bool integer,bool color,bool boolean,double *out)
{
    if (boolean) {
        if (value->kind != SULFUR_EMBED_BOOL) return false;
        *out = value->as.boolean;
        return true;
    }
    if (integer) {
        int64_t result;
        if (sulfur_embed_value_to_i64(value,&result) != SULFUR_STATUS_SUCCESS || result < INT32_MIN || result > INT32_MAX)
            return false;
        *out = (double)result;
        return true;
    }
    return sulfur_embed_value_to_f64(value,out) == SULFUR_STATUS_SUCCESS &&
        isfinite(*out) && (!color || (*out >= 0 && *out <= 1));
}

static bool script_text(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_STRING &&
        memchr(value->as.string.data,'\0',value->as.string.size) == NULL;
}

static sulfur_status script_send_value(sulfur_x3d_runtime *runtime,uint32_t field,const sulfur_embed_value *value,
    const struct x3d_script_access *access,double time,bool output)
{
    sulfur_event_endpoint endpoint = runtime->fields[field].output;
    if (output && endpoint == 0) return SULFUR_STATUS_SUCCESS;
    if (!output) {
        const sulfur_status status = x3d_internal_route_endpoint(runtime,field,false,&endpoint);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    const sulfur_x3d_field_type type = runtime->model->route_fields[field].definition->type;
    struct x3d_event_value payload = {0};
    double *samples = NULL;
    char *strings = NULL;
    uint32_t *nodes = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (type == SULFUR_X3D_SFSTRING) {
        if (!script_text(value)) return SULFUR_STATUS_INVALID_ARGUMENT;
        payload.text = value->as.string.data;
    } else if (type == SULFUR_X3D_MFSTRING) {
        if (value->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
        size_t bytes = 0;
        for (size_t i = 0; i < value->as.array.count; ++i) {
            const sulfur_embed_value *item = &value->as.array.items[i];
            if (!script_text(item) || item->as.string.size >= SIZE_MAX-bytes) return SULFUR_STATUS_INVALID_ARGUMENT;
            bytes += item->as.string.size+1;
        }
        strings = malloc(bytes != 0 ? bytes : 1);
        if (strings == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        payload.strings = strings;
        payload.count = value->as.array.count;
        for (size_t i = 0; i < payload.count; ++i) {
            const sulfur_embed_value *item = &value->as.array.items[i];
            memcpy(strings+payload.bytes,item->as.string.data,item->as.string.size);
            strings[payload.bytes+item->as.string.size] = '\0';
            payload.bytes += item->as.string.size+1;
        }
    } else if (type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE) {
        const bool multiple = type == SULFUR_X3D_MFNODE;
        if (multiple && value->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
        payload.count = multiple ? value->as.array.count : 1;
        if (access == NULL || payload.count > SIZE_MAX/sizeof(*nodes)) return SULFUR_STATUS_INVALID_RANGE;
        nodes = malloc(payload.count != 0 ? payload.count*sizeof(*nodes) : 1);
        if (nodes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < payload.count; ++i) {
            const sulfur_embed_value *handle = multiple ? &value->as.array.items[i] : value;
            if (handle->kind == SULFUR_EMBED_NULL) {
                nodes[i] = UINT32_MAX;
                continue;
            }
            const uint64_t reference = script_token_id(access,handle);
            if (reference == 0) {
                status = SULFUR_STATUS_UNSUPPORTED;
                break;
            }
            nodes[i] = reference > UINT64_MAX-access->created_capacity ? access->created[UINT64_MAX-reference] :
                reference <= access->count ? runtime->model->route_nodes[access->references[reference-1]].definition : UINT32_MAX;
            if (nodes[i] == UINT32_MAX) status = SULFUR_STATUS_UNSUPPORTED;
        }
        payload.nodes = nodes;
    } else if (type == SULFUR_X3D_SFIMAGE || type == SULFUR_X3D_MFIMAGE) {
        if (value->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
        const bool multiple = type == SULFUR_X3D_MFIMAGE;
        const size_t rows = multiple ? value->as.array.count : 1;
        size_t total = 0;
        for (size_t i = 0; i < rows; ++i) {
            const sulfur_embed_value *image = multiple ? &value->as.array.items[i] : value;
            if (image->kind != SULFUR_EMBED_ARRAY || image->as.array.count < 3 ||
                image->as.array.count > SIZE_MAX/sizeof(*samples)-total)
                return SULFUR_STATUS_INVALID_RANGE;
            total += image->as.array.count;
        }
        samples = malloc(total*sizeof(*samples));
        if (samples == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < rows; ++i) {
            const sulfur_embed_value *image = multiple ? &value->as.array.items[i] : value;
            double *pixels = samples+payload.count;
            for (size_t j = 0; status == SULFUR_STATUS_SUCCESS && j < image->as.array.count; ++j) {
                int64_t pixel;
                if (sulfur_embed_value_to_i64(&image->as.array.items[j],&pixel) != SULFUR_STATUS_SUCCESS ||
                    pixel < INT32_MIN || pixel > UINT32_MAX) status = SULFUR_STATUS_INVALID_ARGUMENT;
                else pixels[j] = (double)pixel;
            }
            if (status == SULFUR_STATUS_SUCCESS &&
                script_image_size(pixels,image->as.array.count) != image->as.array.count)
                status = SULFUR_STATUS_INVALID_ARGUMENT;
            payload.count += image->as.array.count;
        }
    } else {
        bool multiple,integer,color;
        unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integer,&color);
        const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
        if (boolean) {
            tuple = 1;
            multiple = type == SULFUR_X3D_MFBOOL;
        }
        if (tuple == 0 || ((multiple || tuple > 1) && value->kind != SULFUR_EMBED_ARRAY))
            return SULFUR_STATUS_INVALID_ARGUMENT;
        const size_t rows = multiple ? value->as.array.count : 1;
        if (rows > SIZE_MAX/sizeof(*samples)/tuple)
            return SULFUR_STATUS_INVALID_RANGE;
        samples = malloc(rows*tuple != 0 ? rows*tuple*sizeof(*samples) : 1);
        if (samples == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < rows; ++i) {
            const sulfur_embed_value *item = multiple ? &value->as.array.items[i] : value;
            if (tuple > 1 && (item->kind != SULFUR_EMBED_ARRAY || item->as.array.count != tuple)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            for (unsigned j = 0; status == SULFUR_STATUS_SUCCESS && j < tuple; ++j) {
                if (!script_number(tuple == 1 ? item : &item->as.array.items[j],integer,color,boolean,&samples[i*tuple+j]))
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        payload.count = rows*tuple;
    }
    if (samples != NULL && status == SULFUR_STATUS_SUCCESS) {
        if (payload.count > sizeof(payload.scalar)/sizeof(*payload.scalar)) payload.values = samples;
        else memcpy(payload.scalar,samples,payload.count*sizeof(*samples));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = output ? sulfur_event_publish(runtime->events,endpoint,time,&payload) :
            sulfur_event_send(runtime->events,endpoint,time,&payload);
    }
    free(samples);
    free(strings);
    free(nodes);
    return status;
}

static sulfur_status script_output(void *user,uint32_t node,const char *name,const sulfur_embed_value *value,double time)
{
    sulfur_x3d_runtime *runtime = user;
    for (uint32_t i = runtime->model->route_nodes[node].first_field; i != UINT32_MAX;
        i = runtime->model->route_fields[i].next) {
        const sulfur_x3d_field_definition *field = runtime->model->route_fields[i].definition;
        if (strcmp(field->name,name) == 0 && x3d_internal_route_access(field,true))
            return script_send_value(runtime,i,value,runtime->nodes[node].script_access,time,
                strcmp(name,"url") != 0 && !(runtime->model->route_nodes[node].major >= 4 && strcmp(name,"load") == 0));
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status script_default(const sulfur_x3d_field_definition *definition,const char *raw,
    sulfur_embed_value *result)
{
    const sulfur_x3d_field_type type = definition->type;
    bool multiple,integer,color;
    unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integer,&color);
    if (type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE)
        return SULFUR_STATUS_SUCCESS;
    if (type == SULFUR_X3D_SFIMAGE || type == SULFUR_X3D_MFIMAGE) {
        const bool multi = type == SULFUR_X3D_MFIMAGE;
        sulfur_x3d_field *parsed;
        sulfur_status status = sulfur_x3d_field_parse(type,raw != NULL ? raw : multi ? "" : "0 0 0",SIZE_MAX,&parsed);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const size_t images = multi ? parsed->count : 1;
        size_t total = 0;
        for (size_t i = 0; i < images && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_x3d_image_field *image = multi ? &parsed->value.images[i] : &parsed->value.image;
            const size_t pixels = (size_t)image->width*image->height;
            if (pixels > SIZE_MAX/sizeof(double)-3-total) status = SULFUR_STATUS_INVALID_RANGE;
            else total += 3+pixels;
        }
        double *packed = status == SULFUR_STATUS_SUCCESS ? malloc((total != 0 ? total : 1)*sizeof(*packed)) : NULL;
        if (status == SULFUR_STATUS_SUCCESS && packed == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_x3d_field_destroy(parsed);
            return status;
        }
        size_t used = 0;
        for (size_t i = 0; i < images; ++i) {
            const sulfur_x3d_image_field *image = multi ? &parsed->value.images[i] : &parsed->value.image;
            packed[used++] = image->width;
            packed[used++] = image->height;
            packed[used++] = image->components;
            for (size_t j = 0; j < (size_t)image->width*image->height; ++j)
                packed[used++] = image->pixels[j];
        }
        status = script_images(packed,used,multi,result);
        free(packed);
        sulfur_x3d_field_destroy(parsed);
        return status;
    }
    const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
    if (raw == NULL) {
        double zero[16] = {0};
        if (type == SULFUR_X3D_SFSTRING) {
            *result = embed_string("");
            return SULFUR_STATUS_SUCCESS;
        }
        if (type == SULFUR_X3D_MFSTRING || type == SULFUR_X3D_MFBOOL || multiple) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY};
            return SULFUR_STATUS_SUCCESS;
        }
        if (type == SULFUR_X3D_SFROTATION) zero[2] = 1;
        if (type == SULFUR_X3D_SFTIME) zero[0] = -1;
        if (tuple == 9 || tuple == 16)
            for (unsigned i = 0; i < tuple; i += tuple == 9 ? 4 : 5) zero[i] = 1;
        tuple = boolean ? 1 : tuple;
        return script_numbers(zero,tuple,tuple,false,integer,boolean,result);
    }
    sulfur_x3d_field *parsed = NULL;
    sulfur_status status = sulfur_x3d_field_parse(type,raw,SIZE_MAX,&parsed);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (type == SULFUR_X3D_SFSTRING) {
        const sulfur_embed_value value = embed_string(parsed->value.strings[0]);
        status = sulfur_embed_value_retain(&value,result);
    } else if (type == SULFUR_X3D_MFSTRING) {
        sulfur_embed_value *items = calloc(parsed->count != 0 ? parsed->count : 1,sizeof(*items));
        if (items == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; items != NULL && i < parsed->count; ++i) items[i] = embed_string(parsed->value.strings[i]);
        const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY,.as.array = {items,parsed->count}};
        if (items != NULL) status = sulfur_embed_value_retain(&array,result);
        free(items);
    } else {
        const size_t count = parsed->count*parsed->tuple_size;
        double *numeric = NULL;
        if ((boolean || integer) && (numeric = malloc((count != 0 ? count : 1)*sizeof(*numeric))) == NULL)
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            const double *numbers = parsed->value.numbers;
            if (boolean || integer) {
                numbers = numeric;
                for (size_t i = 0; i < count; ++i) {
                    numeric[i] = type == SULFUR_X3D_SFBOOL ? parsed->value.boolean :
                        type == SULFUR_X3D_MFBOOL ? parsed->value.booleans[i] : parsed->value.integers[i];
                }
            }
            status = script_numbers(numbers,count,parsed->tuple_size,multiple || type == SULFUR_X3D_MFBOOL,
                integer,boolean,result);
        }
        free(numeric);
    }
    sulfur_x3d_field_destroy(parsed);
    return status;
}

static const sulfur_x3d_node *script_field_declaration(const sulfur_x3d_document *document,
    const sulfur_x3d_node *source,const char *name)
{
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,source->first_child); child != NULL;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"field") != 0) continue;
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document,child->id,"name");
        if (field != NULL && strcmp(field->raw,name) == 0) return child;
    }
    return NULL;
}

static sulfur_status script_token(struct x3d_script_access *access,uint64_t id,sulfur_embed_value *value)
{
    sulfur_embed_sandbox_handle handle;
    sulfur_status status = sulfur_embed_sandbox_broker_issue(access->broker,SULFUR_EXECUTION_SCENE,id,&handle);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    static const char digits[] = "0123456789abcdef";
    char text[2*sizeof(handle.bytes)+1];
    for (size_t i = 0; i < sizeof(handle.bytes); ++i) {
        text[2*i] = digits[handle.bytes[i] >> 4U];
        text[2*i+1] = digits[handle.bytes[i] & 15U];
    }
    text[sizeof(text)-1] = '\0';
    const sulfur_embed_value token = embed_string(text);
    status = sulfur_embed_value_retain(&token,value);
    return status;
}

static uint64_t script_token_id(const struct x3d_script_access *access,const sulfur_embed_value *value)
{
    sulfur_embed_sandbox_handle handle;
    if (!script_text(value) || value->as.string.size != 2*sizeof(handle.bytes)) return 0;
    for (size_t i = 0; i < sizeof(handle.bytes); ++i) {
        unsigned code = 0;
        for (unsigned j = 0; j < 2; ++j) {
            const char c = value->as.string.data[2*i+j];
            if (c >= '0' && c <= '9') code = 16U*code+(unsigned)(c-'0');
            else if (c >= 'a' && c <= 'f') code = 16U*code+(unsigned)(c-'a'+10);
            else return 0;
        }
        handle.bytes[i] = (unsigned char)code;
    }
    uint64_t id = 0;
    const sulfur_embed_value token = {.kind = SULFUR_EMBED_BYTES,.as.bytes = {handle.bytes,sizeof(handle.bytes)}};
    (void)sulfur_embed_sandbox_broker_resolve(access->broker,SULFUR_EXECUTION_SCENE,&token,&id);
    return id;
}

static sulfur_status script_read_transform(const sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    sulfur_embed_value *value)
{
    const struct x3d_runtime_node *current = &runtime->nodes[node];
    const sulfur_spatial_transform *transform = &current->transform;
    sulfur_vec3d vector;
    if (strcmp(name,"visible") == 0) {
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,.as.boolean = current->visible};
        return SULFUR_STATUS_SUCCESS;
    }
    if (runtime->model->route_nodes[node].kind != ROUTE_TRANSFORM) return SULFUR_STATUS_UNSUPPORTED;
    if (strcmp(name,"translation") == 0) vector = transform->translation;
    else if (strcmp(name,"center") == 0) vector = transform->center;
    else if (strcmp(name,"scale") == 0) vector = transform->scale;
    else {
        const bool rotation = strcmp(name,"rotation") == 0;
        if (!rotation && strcmp(name,"scaleOrientation") != 0) return SULFUR_STATUS_UNSUPPORTED;
        double angle;
        const sulfur_status status = sulfur_quatd_to_axis_angle(rotation ? transform->rotation :
            transform->scale_orientation,&vector,&angle);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const double values[] = {vector.x,vector.y,vector.z,angle/runtime->model->route_nodes[node].angle_unit};
        return script_numbers(values,4,4,false,false,false,value);
    }
    const double values[] = {vector.x,vector.y,vector.z};
    return script_numbers(values,3,3,false,false,false,value);
}

static sulfur_status script_read_field(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,
    sulfur_embed_value *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (node->kind == ROUTE_COORDINATE || node->kind == ROUTE_NORMAL) {
        const char *field_name = node->kind == ROUTE_COORDINATE ? "point" : "vector";
        if (strcmp(name,field_name) != 0) return SULFUR_STATUS_UNSUPPORTED;
        const sulfur_x3d_field *authored = sulfur_x3d_find_field(node->document,node->document_node,field_name);
        const unsigned tuple = authored != NULL && authored->tuple_size != 0 ? authored->tuple_size : 3;
        const size_t count = authored != NULL ? authored->count*tuple : 0;
        return script_numbers(authored != NULL ? authored->value.numbers : NULL,count,tuple,true,false,false,value);
    }
    if (node->interpolator == UINT32_MAX) return script_read_transform(runtime,index,name,value);
    const struct x3d_interpolator *source = runtime->model->interpolators[node->interpolator];
    if ((source->info.output_field != NULL && strcmp(name,source->info.output_field) == 0) ||
        (source->info.normal_field != NULL && strcmp(name,source->info.normal_field) == 0)) {
        const uint32_t slot = node->interpolator;
        sulfur_x3d_interpolator_result latest;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (runtime->interpolation != NULL) {
            if (!runtime->interpolation->states[slot].initialized)
                status = x3d_internal_evaluate_interpolator(source,runtime->interpolation,(sulfur_vec2f){0},0,true);
            latest = runtime->interpolation->states[slot].result;
        } else status = sulfur_x3d_interpolator_get_result(runtime->model,runtime->instance,slot,&latest);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (source->info.normal_field != NULL && strcmp(name,source->info.normal_field) == 0)
            return script_numbers((double[]){latest.normal.x,latest.normal.y,latest.normal.z},3,3,false,false,false,value);
        const size_t count = (size_t)latest.count*latest.components;
        double *numbers = malloc((count != 0 ? count : 1)*sizeof(*numbers));
        if (numbers == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; i < count; ++i) numbers[i] = latest.values[i];
        bool multiple, integer, color;
        const unsigned tuple = x3d_numeric_field_shape(latest.type,&multiple,&integer,&color);
        status = script_numbers(numbers,count,tuple,multiple,integer,false,value);
        free(numbers);
        return status;
    }
    const bool keys = strcmp(name,"key") == 0;
    if (!keys && strcmp(name,"keyValue") != 0) return SULFUR_STATUS_UNSUPPORTED;
    const unsigned slot = keys ? 0 : 1;
    const unsigned tuple = keys ? 1 : source->type->components;
    const struct x3d_interpolator_state *state = runtime->interpolation != NULL ?
        &runtime->interpolation->states[node->interpolator] : NULL;
    const bool edited = state != NULL && state->has_authored_edit[slot];
    const double *samples = edited ? state->authored_edits[slot] : keys ? source->authored.keys : source->authored.values;
    const size_t count = edited ? state->authored_edit_counts[slot] :
        keys ? source->authored.key_count : source->authored.value_count;
    return script_numbers(samples,count*tuple,tuple,true,false,false,value);
}

static sulfur_status script_connect(struct x3d_script_access *access,const sulfur_embed_value *args,
    uint32_t from,sulfur_embed_value *result)
{
    sulfur_x3d_runtime *runtime = access->runtime;
    const uint64_t destination = script_token_id(access,&args[2]);
    if (destination == 0 || destination > access->count || !script_text(&args[1]) || !script_text(&args[3]))
        return SULFUR_STATUS_UNSUPPORTED;
    const uint32_t to = access->references[destination-1];
    const struct x3d_route_node *nodes = runtime->model->route_nodes;
    const uint32_t output = x3d_internal_runtime_route_field(runtime,&nodes[from],args[1].as.string.data,true);
    const uint32_t input = x3d_internal_runtime_route_field(runtime,&nodes[to],args[3].as.string.data,false);
    if (output == UINT32_MAX || input == UINT32_MAX ||
        runtime->model->route_fields[output].definition->type != runtime->model->route_fields[input].definition->type)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_event_endpoint source,target;
    if (access->route_count >= access->resources) return SULFUR_STATUS_RESOURCE_BUSY;
    if (!script_grow((void **)&access->routes,&access->route_capacity,sizeof(*access->routes),access->route_count+1))
        return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = x3d_internal_route_endpoint(runtime,output,true,&source);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_route_endpoint(runtime,input,false,&target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_event_connection connection;
    status = sulfur_event_connect_new(runtime->events,source,target,&connection);
    if (status == SULFUR_STATUS_SUCCESS) {
        access->routes[access->route_count++] = connection;
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_U64,.as.u64 = connection};
    }
    return status;
}

static sulfur_status script_create_node(struct x3d_script_access *access,const sulfur_embed_value *type,
    uint32_t parent,sulfur_embed_value *result)
{
    if (!script_text(type) || !x3d_internal_token_in("Group Transform",type->as.string.data)) return SULFUR_STATUS_UNSUPPORTED;
    sulfur_x3d_runtime *runtime = access->runtime;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    if (sulfur_scene_definition_slots(asset) >= runtime->root->model->composition_limits.max_definitions)
        return SULFUR_STATUS_RESOURCE_BUSY;
    size_t slot = 0;
    while (slot < access->created_capacity && access->created[slot] != UINT32_MAX) ++slot;
    if (slot == access->created_capacity) {
        /* The broker's resource budget bounds live created nodes through their handles. */
        size_t capacity = access->created_capacity, parents = access->created_capacity;
        if (!script_grow((void **)&access->created,&capacity,sizeof(*access->created),slot+1) ||
            !script_grow((void **)&access->parent,&parents,sizeof(*access->parent),slot+1))
            return SULFUR_STATUS_ALLOCATION_FAILED;
        const size_t grown = capacity < parents ? capacity : parents;
        for (size_t i = slot; i < grown; ++i) access->created[i] = UINT32_MAX;
        access->created_capacity = grown;
    }
    const sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t created;
    sulfur_status status = sulfur_scene_instance_add_definition(runtime->instance,&node,&created);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = script_token(access,UINT64_MAX-slot,result);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_scene_instance_add_definition_children(runtime->instance,parent,&created,1);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_embed_sandbox_broker_revoke(access->broker,SULFUR_EXECUTION_SCENE,UINT64_MAX-slot);
        (void)sulfur_scene_instance_remove_definition(runtime->instance,created);
        sulfur_embed_value_release(result);
    } else {
        access->created[slot] = created;
        access->parent[slot] = parent;
    }
    return status;
}

static sulfur_status script_remove_node(struct x3d_script_access *access,size_t slot)
{
    sulfur_scene_instance *instance = access->runtime->instance;
    const uint32_t definition = access->created[slot];
    const uint32_t parent = access->parent[slot];
    sulfur_status status = sulfur_scene_instance_remove_definition_children(instance,parent,&definition,1);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_remove_definition(instance,definition);
        if (status != SULFUR_STATUS_SUCCESS)
            (void)sulfur_scene_instance_add_definition_children(instance,parent,&definition,1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        access->created[slot] = UINT32_MAX;
        sulfur_embed_sandbox_broker_revoke(access->broker,SULFUR_EXECUTION_SCENE,UINT64_MAX-slot);
    }
    return status;
}

void x3d_internal_destroy_script_state(struct x3d_runtime_node *node)
{
    struct x3d_script_access *access = node->script_access;
    if (access == NULL) return;
    sulfur_x3d_runtime *runtime = access->runtime;
    x3d_script_destroy(node->script);
    node->script = NULL;
    node->script_access = NULL;
    --runtime->root->scripts;
    for (size_t i = 0; i < access->route_count; ++i) (void)sulfur_event_disconnect(runtime->events,access->routes[i]);
    for (size_t i = 0; i < access->created_capacity; ++i) {
        if (access->created[i] != UINT32_MAX) (void)script_remove_node(access,i);
    }
    for (size_t i = 0; i < access->count; ++i) sulfur_embed_value_release(&access->reference_tokens[i]);
    sulfur_embed_sandbox_broker_destroy(access->broker);
    free(access->references);
    free(access->reference_tokens);
    free(access->created);
    free(access->parent);
    free(access->routes);
    free(access);
}

static bool script_tuple(const sulfur_embed_value *value,double *components,size_t length)
{
    if (value->kind != SULFUR_EMBED_ARRAY || value->as.array.count != length) return false;
    for (size_t i = 0; i < length; ++i)
        if (!script_number(&value->as.array.items[i],false,false,false,&components[i])) return false;
    return true;
}

static sulfur_status script_rotation(const char *method,const sulfur_embed_value *args,size_t count,
    sulfur_embed_value *result)
{
    double components[4];
    if (!script_tuple(args,components,4)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_quatd first, second, rotation;
    sulfur_status status = sulfur_quatd_from_axis_angle((sulfur_vec3d){components[0],components[1],components[2]},
        components[3],&first);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (count == 1 && strcmp(method,"inverse") == 0) {
        status = sulfur_quatd_inverse(first,&rotation);
    } else {
        if (count < 2 || !script_tuple(&args[1],components,4)) return SULFUR_STATUS_INVALID_ARGUMENT;
        status = sulfur_quatd_from_axis_angle((sulfur_vec3d){components[0],components[1],components[2]},components[3],&second);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (count == 2 && strcmp(method,"multiply") == 0) rotation = sulfur_quatd_multiply(first,second);
        else if (count == 3 && strcmp(method,"slerp") == 0) {
            double amount;
            if (!script_number(&args[2],false,false,false,&amount) || amount < 0 || amount > 1)
                return SULFUR_STATUS_INVALID_ARGUMENT;
            status = sulfur_quatd_slerp(first,second,amount,&rotation);
        } else return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d axis;
    double angle;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_quatd_to_axis_angle(rotation,&axis,&angle);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    return script_numbers((double[]){axis.x,axis.y,axis.z,angle},4,4,false,false,false,result);
}

static sulfur_status script_vector(const sulfur_embed_value *args,size_t count,sulfur_embed_value *result)
{
    if (count < 2 || count > 3 || !script_text(args) || args[1].kind != SULFUR_EMBED_ARRAY)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *method = args[0].as.string.data;
    const size_t width = args[1].as.array.count;
    double first[4] = {0}, second[4] = {0};
    if (width < 2 || width > 4 || !script_tuple(&args[1],first,width)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_vec4d a = {first[0],first[1],first[2],first[3]};
    sulfur_vec4d v = {0};
    if (count == 2) {
        if (strcmp(method,"length") == 0) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = sulfur_vec4d_length(a)};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(method,"negate") == 0) v = sulfur_vec4d_scale(a,-1);
        else if (strcmp(method,"normalize") == 0) {
            if (sulfur_vec4d_length_sq(a) != 0 && sulfur_vec4d_normalize(a,&v) != SULFUR_STATUS_SUCCESS)
                return SULFUR_STATUS_INVALID_ARGUMENT;
        } else return SULFUR_STATUS_INVALID_ARGUMENT;
    } else if (x3d_internal_token_in("multiply divide",method)) {
        double factor;
        if (!script_number(&args[2],false,false,false,&factor)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (strcmp(method,"divide") == 0) {
            if (factor == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
            factor = 1/factor;
        }
        v = sulfur_vec4d_scale(a,factor);
    } else {
        if (!script_tuple(&args[2],second,width)) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_vec4d b = {second[0],second[1],second[2],second[3]};
        if (strcmp(method,"add") == 0) v = sulfur_vec4d_add(a,b);
        else if (strcmp(method,"subtract") == 0) v = sulfur_vec4d_sub(a,b);
        else if (strcmp(method,"dot") == 0) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = sulfur_vec4d_dot(a,b)};
            return SULFUR_STATUS_SUCCESS;
        } else if (width == 3 && strcmp(method,"cross") == 0) {
            const sulfur_vec3d cross = sulfur_vec3d_cross((sulfur_vec3d){a.x,a.y,a.z},(sulfur_vec3d){b.x,b.y,b.z});
            v = (sulfur_vec4d){cross.x,cross.y,cross.z,0};
        } else return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return script_numbers((double[]){v.x,v.y,v.z,v.w},width,(unsigned)width,false,false,false,result);
}

static sulfur_status script_matrix(const sulfur_embed_value *args,size_t count,sulfur_embed_value *result)
{
    if (count < 2 || count > 3 || !script_text(args) || args[1].kind != SULFUR_EMBED_ARRAY)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *method = args[0].as.string.data;
    const size_t width = args[1].as.array.count;
    double first[16], second[16];
    const bool left = strcmp(method,"multLeft") == 0;
    if ((width != 9 && width != 16) || !script_tuple(&args[1],first,width)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (count == 3 && x3d_internal_token_in("multVecMatrix multMatrixVec",method)) {
        const bool row = strcmp(method,"multVecMatrix") == 0;
        if (width == 9) {
            sulfur_mat3d matrix;
            memcpy(matrix.m,first,sizeof(matrix.m));
            if (!script_tuple(&args[2],second,2)) return SULFUR_STATUS_INVALID_ARGUMENT;
            const sulfur_vec3d point = sulfur_mat3d_mul_vec(row ? sulfur_mat3d_transpose(matrix) : matrix,
                (sulfur_vec3d){second[0],second[1],1});
            if (point.z == 0 || !isfinite(point.z)) return SULFUR_STATUS_INVALID_ARGUMENT;
            return script_numbers((double[]){point.x/point.z,point.y/point.z},2,2,false,false,false,result);
        }
        sulfur_mat4d matrix;
        memcpy(matrix.m,first,sizeof(matrix.m));
        if (!script_tuple(&args[2],second,3)) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_vec3d point;
        const sulfur_status status = sulfur_transform_point_f64(row ? sulfur_mat4d_transpose(matrix) : matrix,
            (sulfur_vec3d){second[0],second[1],second[2]},&point);
        return status == SULFUR_STATUS_SUCCESS ?
            script_numbers((double[]){point.x,point.y,point.z},3,3,false,false,false,result) : status;
    }
    if ((count == 3 && (!x3d_internal_token_in("multLeft multRight",method) || !script_tuple(&args[2],second,width))) ||
        (count == 2 && !x3d_internal_token_in("inverse transpose",method))) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool transpose = strcmp(method,"transpose") == 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (width == 9) {
        sulfur_mat3d a, b, m;
        memcpy(a.m,first,sizeof(a.m));
        if (count == 3) {
            memcpy(b.m,second,sizeof(b.m));
            m = left ? sulfur_mat3d_multiply(b,a) : sulfur_mat3d_multiply(a,b);
        } else if (transpose) m = sulfur_mat3d_transpose(a);
        else status = sulfur_mat3d_inverse(a,&m);
        if (status == SULFUR_STATUS_SUCCESS) memcpy(first,m.m,sizeof(m.m));
    } else {
        sulfur_mat4d a, b, m;
        memcpy(a.m,first,sizeof(a.m));
        if (count == 3) {
            memcpy(b.m,second,sizeof(b.m));
            m = left ? sulfur_mat4d_multiply(b,a) : sulfur_mat4d_multiply(a,b);
        } else if (transpose) m = sulfur_mat4d_transpose(a);
        else status = sulfur_mat4d_inverse(a,&m);
        if (status == SULFUR_STATUS_SUCCESS) memcpy(first,m.m,sizeof(m.m));
    }
    return status == SULFUR_STATUS_SUCCESS ? script_numbers(first,width,(unsigned)width,false,false,false,result) : status;
}

static sulfur_status script_matrix_transform(const sulfur_embed_value *arguments,size_t count,sulfur_embed_value *result)
{
    if (count > 5) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_spatial_transform transform = {.scale = {1,1,1},.rotation = {0,0,0,1},.scale_orientation = {0,0,0,1}};
    sulfur_vec3d *const vectors[] = {&transform.translation,NULL,&transform.scale,NULL,&transform.center};
    for (size_t i = 0; i < count; ++i) {
        if (arguments[i].kind == SULFUR_EMBED_NULL) continue;
        double components[4];
        if (!script_tuple(&arguments[i],components,vectors[i] != NULL ? 3 : 4)) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_vec3d vector = {components[0],components[1],components[2]};
        if (vectors[i] != NULL) *vectors[i] = vector;
        else if (components[3] != 0) {
            sulfur_quatd *rotation = i == 1 ? &transform.rotation : &transform.scale_orientation;
            const sulfur_status status = sulfur_quatd_from_axis_angle(vector,components[3],rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    sulfur_mat4d matrix;
    const sulfur_status status = sulfur_transform_spatial_f64(&transform,&matrix);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_mat4d rows = sulfur_mat4d_transpose(matrix);
    return script_numbers(rows.m,16,16,false,false,false,result);
}

static sulfur_status script_math(const sulfur_embed_value *args,size_t count,sulfur_embed_value *result)
{
    if (count < 2 || count > 4 || !script_text(args)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *name = args[0].as.string.data;
    if (x3d_internal_token_in("inverse multiply slerp",name)) return script_rotation(name,args+1,count-1,result);
    if (!x3d_internal_token_in("multVec fromDirections",name)) return script_vector(args,count,result);
    if (count != 3) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool rotate = strcmp(name,"multVec") == 0;
    double first[4] = {0}, second[3];
    if (!script_tuple(&args[1],first,rotate ? 4 : 3) || !script_tuple(&args[2],second,3))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_vec3d a = {first[0],first[1],first[2]}, b = {second[0],second[1],second[2]};
    sulfur_quatd rotation = sulfur_quatd_identity();
    sulfur_vec3d value;
    if (rotate) {
        if ((first[3] != 0 && sulfur_quatd_from_axis_angle(a,first[3],&rotation) != SULFUR_STATUS_SUCCESS) ||
            sulfur_quatd_rotate_vec3(rotation,b,&value) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
        return script_numbers((double[]){value.x,value.y,value.z},3,3,false,false,false,result);
    }
    double angle;
    if (sulfur_quatd_from_directions(a,b,&rotation) != SULFUR_STATUS_SUCCESS ||
        sulfur_quatd_to_axis_angle(rotation,&value,&angle) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    return script_numbers((double[]){value.x,value.y,value.z,angle},4,4,false,false,false,result);
}

static uint32_t script_reference_slot(const struct x3d_script_access *access,uint32_t scope,uint32_t document_node)
{
    for (size_t i = 0; i < access->count; ++i) {
        const struct x3d_route_node *candidate = &access->runtime->model->route_nodes[access->references[i]];
        if (candidate->scope == scope && candidate->document_node == document_node) return (uint32_t)i;
    }
    return UINT32_MAX;
}

static sulfur_status script_read_nodes(const struct x3d_script_access *access,uint32_t index,const char *name,
    bool multiple,sulfur_embed_value *value)
{
    const struct x3d_route_node *node = &access->runtime->model->route_nodes[index];
    const sulfur_x3d_node *source = sulfur_x3d_get_node(node->document,node->document_node);
    sulfur_embed_value *tokens = NULL;
    size_t count = 0, capacity = 0;
    bool present = false;
    for (const sulfur_x3d_node *child = source != NULL ? sulfur_x3d_get_node(node->document,source->first_child) : NULL;
        child != NULL; child = sulfur_x3d_get_node(node->document,child->next_sibling)) {
        if (child->container_field == NULL || strcmp(child->container_field,name) != 0) continue;
        const sulfur_x3d_node *target = script_reference(node->document,source,child);
        if (target == NULL) continue;
        present = true;
        const uint32_t slot = script_reference_slot(access,node->scope,target->id);
        if (slot == UINT32_MAX) continue;
        if (!script_grow((void **)&tokens,&capacity,sizeof(*tokens),count+1)) {
            free(tokens);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        tokens[count++] = access->reference_tokens[slot];
        if (!multiple) break;
    }
    if (count == 0) {
        if (present) return SULFUR_STATUS_UNSUPPORTED;
        if (multiple) *value = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY};
        else *value = (sulfur_embed_value){.kind = SULFUR_EMBED_NULL};
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY,.as.array = {tokens,count}};
    const sulfur_status status = sulfur_embed_value_retain(multiple ? &array : &tokens[0],value);
    free(tokens);
    return status;
}

static sulfur_status script_access_call(sulfur_embed_context *context,void *object,const sulfur_embed_value *arguments,
    size_t count,sulfur_embed_value *result,sulfur_embed_diagnostic *diagnostic,void *user)
{
    (void)context;
    (void)object;
    (void)count;
    (void)diagnostic;
    struct x3d_script_access *access = user;
    sulfur_x3d_runtime *runtime = access->runtime;
    const x3d_script *script = runtime->nodes[access->script].script;
    const double time = x3d_script_timestamp(script);
    if (!script_text(&arguments[0])) return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *operation = arguments[0].as.string.data;
    const sulfur_embed_value *args = arguments[1].as.array.items;
    const size_t length = arguments[1].as.array.count;
    if (strcmp(operation,"math") == 0) return script_math(args,length,result);
    if (strcmp(operation,"vector") == 0) return script_vector(args,length,result);
    if (strcmp(operation,"matrix") == 0) return script_matrix(args,length,result);
    if (strcmp(operation,"matrixTransform") == 0) return script_matrix_transform(args,length,result);
    if (length == 3 && x3d_internal_token_in("getHSV setHSV",operation)) {
        double component[3];
        for (unsigned i = 0; i < 3; ++i)
            if (!script_number(&args[i],false,true,false,&component[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_vec3d input = {component[0],component[1],component[2]};
        sulfur_vec3d color;
        const sulfur_status status = strcmp(operation,"getHSV") == 0 ? sulfur_animation_rgb_to_hsv(input,&color) :
            sulfur_animation_hsv_to_rgb(input,&color);
        return status == SULFUR_STATUS_SUCCESS ?
            script_numbers((double[]){color.x,color.y,color.z},3,3,false,false,false,result) : status;
    }
    if (length == 0 && strcmp(operation,"time") == 0) {
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = time};
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 0 && strcmp(operation,"version") == 0) {
        const sulfur_embed_value version = embed_string(sulfur_version_string());
        return sulfur_embed_value_retain(&version,result);
    }
    if (length == 1 && strcmp(operation,"unsupported") == 0 && script_text(args)) {
        x3d_internal_runtime_diagnostic(runtime,access->script,SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING,
            args[0].as.string.data,NULL,"Browser or Scene service unavailable");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const struct x3d_route_node *owner = &runtime->model->route_nodes[access->script];
    const sulfur_x3d_information *document = sulfur_x3d_get_information(owner->document);
    const char *source = x3d_document_node_source(owner->document,owner->document_node);
    if (length == 0 && x3d_internal_token_in("worldURL specificationVersion",operation)) {
        const char *text = strcmp(operation,"worldURL") == 0 ? source : document->version;
        return text != NULL ? sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {text,strlen(text)}},result) : SULFUR_STATUS_SUCCESS;
    }
    if (length == 1 && strcmp(operation,"meta") == 0 && script_text(args)) {
        for (size_t i = 0; (source == NULL || (document->source != NULL && strcmp(source,document->source) == 0)) &&
            i < document->metadata_count; ++i) {
            const sulfur_x3d_metadata *meta = sulfur_x3d_get_metadata(owner->document,i);
            if (meta->kind == SULFUR_X3D_META && strcmp(meta->name,args[0].as.string.data) == 0) {
                const sulfur_embed_value text = embed_string(meta->content);
                return sulfur_embed_value_retain(&text,result);
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 1 && strcmp(operation,"named") == 0 && script_text(args)) {
        for (size_t i = 0; i < access->count; ++i) {
            const struct x3d_route_node *target = &runtime->model->route_nodes[access->references[i]];
            const sulfur_x3d_node *node = sulfur_x3d_get_node(target->document,target->document_node);
            if (node != NULL && node->def != NULL && strcmp(node->def,args[0].as.string.data) == 0)
                return sulfur_embed_value_retain(&access->reference_tokens[i],result);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_script_configuration *config = &runtime->root->script_config;
    if (length == 1 && strcmp(operation,"print") == 0 && script_text(args)) {
        /* A finite policy's output budget also bounds console text; zero leaves it unbounded. */
        if (config->policy != NULL && config->policy->lifetime == SULFUR_EXECUTION_FINITE &&
            config->policy->limits.output_bytes != 0) {
            const size_t limit = config->policy->limits.output_bytes;
            if (access->console_bytes > limit) return SULFUR_STATUS_SUCCESS;
            if (args[0].as.string.size >= limit-access->console_bytes) {
                access->console_bytes = limit+1;
                x3d_internal_runtime_diagnostic(runtime,access->script,SULFUR_X3D_DIAGNOSTIC_LIMIT,"Browser.print",NULL,
                    "Script console output limit reached");
                return SULFUR_STATUS_SUCCESS;
            }
            access->console_bytes += args[0].as.string.size+1;
        }
        if (config->print != NULL) config->print(time,args[0].as.string.data,config->print_user);
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 1 && strcmp(operation,"resource") == 0) {
        if (!x3d_script_available(script) || runtime->retiring_scripts || runtime->root->shutting_down_scripts ||
            !x3d_internal_active_scope(runtime,runtime->model->route_nodes[access->script].scope)) return SULFUR_STATUS_UNSUPPORTED;
        uint64_t identity;
        if (sulfur_embed_value_to_u64(args,&identity) != SULFUR_STATUS_SUCCESS || identity == 0)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        const struct x3d_route_node *node = &runtime->model->route_nodes[access->script];
        for (size_t i = 0; i < config->resource_count; ++i) {
            const sulfur_x3d_script_resource *resource = &config->resources[i];
            if (resource->identity == identity && resource->script.scope == node->scope+runtime->scope_base &&
                resource->script.source_node == node->source) {
                *result = (sulfur_embed_value){.kind = SULFUR_EMBED_BYTES,.as.bytes = {resource->data,resource->size}};
                return SULFUR_STATUS_SUCCESS;
            }
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (length == 0 || runtime->retiring_scripts || runtime->root->shutting_down_scripts ||
        (!x3d_script_available(script) && !x3d_script_in_shutdown(script)) ||
        !x3d_internal_active_scope(runtime,runtime->model->route_nodes[access->script].scope))
        return SULFUR_STATUS_UNSUPPORTED;
    if (!access->direct && !x3d_internal_token_in("read nodeName nodeFields",operation)) {
        x3d_internal_runtime_diagnostic(runtime,access->script,SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION,operation,NULL,
            "Scene mutation requires directOutput");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool routes = config->allow_routes && (config->policy == NULL ||
        sulfur_execution_policy_allows(config->policy,SULFUR_EXECUTION_SUBSYSTEM,"x3d.routes",0));
    if (length == 1 && routes && strcmp(operation,"unroute") == 0) {
        uint64_t connection;
        if (sulfur_embed_value_to_u64(args,&connection) != SULFUR_STATUS_SUCCESS || connection == 0)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        for (size_t i = 0; i < access->route_count; ++i) {
            if (access->routes[i] == connection) {
                access->routes[i] = access->routes[--access->route_count];
                return sulfur_event_disconnect(runtime->events,connection);
            }
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool create = length == 2 && access->hierarchy && strcmp(operation,"create") == 0;
    const uint64_t id = script_token_id(access,&args[create ? 1 : 0]);
    if (id == 0) return SULFUR_STATUS_UNSUPPORTED;
    if (id > UINT64_MAX-access->created_capacity) {
        const size_t slot = (size_t)(UINT64_MAX-id);
        if (length != 1 || !access->hierarchy || strcmp(operation,"remove") != 0 ||
            access->created[slot] == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        return script_remove_node(access,slot);
    }
    if (id > access->count) return SULFUR_STATUS_UNSUPPORTED;
    const uint32_t index = access->references[id-1];
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    if (node->definition != UINT32_MAX && sulfur_scene_get_definition(asset->native_scene,node->definition) == NULL)
        return SULFUR_STATUS_UNSUPPORTED;
    if (length == 1 && strcmp(operation,"nodeName") == 0)
        return sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {node->node_type,strlen(node->node_type)}},result);
    if (length == 1 && strcmp(operation,"nodeFields") == 0) {
        size_t count;
        const sulfur_x3d_field_definition *fields = sulfur_x3d_get_field_definitions(node->node_type,&count);
        sulfur_embed_value (*entries)[3] = calloc(count+1,sizeof(*entries));
        sulfur_embed_value *rows = calloc(count+1,sizeof(*rows));
        if (entries == NULL || rows == NULL) {
            free(entries);
            free(rows);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        size_t used = 0;
        for (size_t i = 0; i < count; ++i) {
            const sulfur_x3d_field_definition *field = &fields[i];
            if (sulfur_x3d_find_field_definition(node->node_type,field->name,node->major) == NULL) continue;
            entries[used][0] = embed_string(field->name);
            entries[used][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = X3D_ACCESS_CONSTANT+field->access};
            entries[used][2] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = field->type};
            rows[used] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {entries[used],3}};
            ++used;
        }
        const sulfur_status status =
            sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {rows,used}},result);
        free(rows);
        free(entries);
        return status;
    }
    if (create && x3d_internal_grouping_node(node->node_type)) return script_create_node(access,&args[0],node->definition,result);
    if (length == 4 && routes && strcmp(operation,"route") == 0)
        return script_connect(access,args,index,result);
    if (length < 2 || !script_text(&args[1])) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (length == 2 && strcmp(operation,"read") == 0) {
        const char *name = args[1].as.string.data;
        const sulfur_x3d_field_definition *field = sulfur_x3d_find_field_definition(node->node_type,name,node->major);
        if (field == NULL || field->access == SULFUR_X3D_INPUT_ONLY) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_embed_value values[] = {embed_string(x3d_field_type_name(field->type)),{0}};
        sulfur_status status = field->type == SULFUR_X3D_SFNODE || field->type == SULFUR_X3D_MFNODE ?
            script_read_nodes(access,index,name,field->type == SULFUR_X3D_MFNODE,&values[1]) :
            script_read_field(runtime,index,name,&values[1]);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_embed_value_retain(&(sulfur_embed_value){
                .kind = SULFUR_EMBED_ARRAY,.as.array = {values,2}},result);
        sulfur_embed_value_release(&values[1]);
        return status;
    }
    if (length == 3 && strcmp(operation,"write") == 0) {
        const uint32_t field = x3d_internal_runtime_route_field(runtime,node,args[1].as.string.data,false);
        if (field != UINT32_MAX) return script_send_value(runtime,field,&args[2],access,time,false);
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

const x3d_script_source *x3d_internal_runtime_script_source(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    const struct x3d_runtime_node *state = &runtime->nodes[index];
    return state->script_replaced ? state->script_override : runtime->model->route_nodes[index].script_source;
}

static sulfur_status start_script(sulfur_x3d_runtime *runtime,uint32_t index,double time)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_x3d_document *document = node->script_document;
    const sulfur_x3d_node *source = sulfur_x3d_get_node(document,node->document_node);
    size_t count;
    const sulfur_x3d_field_definition *fields = sulfur_x3d_get_script_fields(document,node->document_node,&count);
    if (count > SIZE_MAX/sizeof(sulfur_embed_value[4])-2) return SULFUR_STATUS_INVALID_RANGE;
    /* Interface tables are sized by the Script's declared fields. */
    sulfur_embed_value (*values)[4] = calloc(count+2,sizeof(*values));
    sulfur_embed_value *rows = calloc(count+2,sizeof(*rows));
    /* Each node field's references are a run of field_references: field_start[i], field_count[i] entries. */
    size_t *field_start = calloc(count+1,sizeof(*field_start));
    size_t *field_count = calloc(count+1,sizeof(*field_count));
    uint32_t *field_references = NULL;
    size_t field_reference_count = 0, field_reference_capacity = 0;
    sulfur_embed_value *node_values = NULL;
    size_t node_value_capacity = 0;
    struct x3d_script_access *access = calloc(1,sizeof(*access));
    if (values == NULL || rows == NULL || field_start == NULL || field_count == NULL || access == NULL) {
        free(values);
        free(rows);
        free(field_start);
        free(field_count);
        free(access);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    access->runtime = runtime;
    access->script = index;
    const sulfur_x3d_field *direct = sulfur_x3d_find_field(document,node->document_node,"directOutput");
    access->direct = direct != NULL && direct->value.boolean;
    sulfur_x3d_script_configuration local = runtime->root->script_config;
    sulfur_execution_policy policy;
    sulfur_execution_policy_default(SULFUR_EXECUTION_X3D,&policy);
    const sulfur_execution_policy *host = local.policy;
    if (host != NULL) {
        policy = *host;
    } else if (local.request_timeout_ns != 0) {
        policy.session.request_wall_ns = local.request_timeout_ns;
        policy.session.startup_wall_ns = local.request_timeout_ns;
    }
    /* The worker's broker issues handles only for references and created nodes the host chose below, so one
     * scene-wide grant covers them; their number is bounded by the policy's resource budget. */
    sulfur_execution_grant grants[2];
    size_t grant_count = 0;
    access->resources = policy.limits.resources;
    bool allocated = true;
    /* A host SCENE grant with identity 0 authorizes every node the Script's own fields reference. */
    const bool scene_wide = host != NULL && sulfur_execution_policy_allows(host,SULFUR_EXECUTION_SCENE,NULL,0);
    const bool allow_broker = host == NULL ||
        sulfur_execution_policy_allows(host,SULFUR_EXECUTION_BINDING,"__sulfur_sai",0);
    if (allow_broker) grants[grant_count++] = (sulfur_execution_grant){
        .access = SULFUR_EXECUTION_BINDING,.name = "__sulfur_sai"};
    if (allow_broker) {
        for (size_t i = 0; i < count; ++i) {
            const sulfur_x3d_field_definition *field = &fields[i];
            if ((field->type != SULFUR_X3D_SFNODE && field->type != SULFUR_X3D_MFNODE) ||
                (field->access != SULFUR_X3D_INITIALIZE_ONLY && field->access != SULFUR_X3D_INPUT_OUTPUT)) continue;
            const sulfur_x3d_node *decl = script_field_declaration(document,source,field->name);
            field_start[i] = field_reference_count;
            for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,decl != NULL ? decl->first_child : UINT32_MAX);
                child != NULL && allocated;
                child = sulfur_x3d_get_node(document,child->next_sibling)) {
                const sulfur_x3d_node *target = script_reference(document,source,child);
                if (target == NULL) continue;
                for (uint32_t n = 0; n < runtime->model->node_count; ++n) {
                    const struct x3d_route_node *candidate = &runtime->model->route_nodes[n];
                    if (candidate->scope != node->scope || candidate->document_node != target->id ||
                        (candidate->definition == UINT32_MAX && candidate->interpolator == UINT32_MAX)) continue;
                    const uint64_t id = ((uint64_t)(candidate->scope+runtime->scope_base)<<32U) | (candidate->source+1U);
                    if (host != NULL && !scene_wide &&
                        !sulfur_execution_policy_allows(host,SULFUR_EXECUTION_SCENE,NULL,id)) break;
                    size_t slot = 0;
                    while (slot < access->count && access->references[slot] != n) ++slot;
                    allocated = (slot < access->count || script_add_reference(access,n)) &&
                        script_grow((void **)&field_references,&field_reference_capacity,sizeof(*field_references),
                            field_reference_count+1);
                    if (!allocated) break;
                    field_references[field_reference_count++] = (uint32_t)slot+1;
                    ++field_count[i];
                    break;
                }
                if (field->type == SULFUR_X3D_SFNODE) break;
            }
        }
        if (access->direct) {
            const size_t authored = access->count;
            for (size_t r = 0; r < authored && allocated; ++r) {
                const struct x3d_route_node *parent = &runtime->model->route_nodes[access->references[r]];
                if (parent->document != document) continue;
                const sulfur_x3d_node *parent_node = sulfur_x3d_get_node(document,parent->document_node);
                for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,
                        parent_node != NULL ? parent_node->first_child : UINT32_MAX);
                    child != NULL && allocated;
                    child = sulfur_x3d_get_node(document,child->next_sibling)) {
                    if (child->container_field == NULL) continue;
                    const sulfur_x3d_field_definition *container = sulfur_x3d_find_field_definition(
                        parent->node_type,child->container_field,parent->major);
                    if (container == NULL || container->access == SULFUR_X3D_INPUT_ONLY ||
                        (container->type != SULFUR_X3D_SFNODE && container->type != SULFUR_X3D_MFNODE)) continue;
                    const sulfur_x3d_node *target = script_reference(document,source,child);
                    if (target == NULL) continue;
                    for (uint32_t n = 0; n < runtime->model->node_count; ++n) {
                        const struct x3d_route_node *candidate = &runtime->model->route_nodes[n];
                        if (candidate->scope != parent->scope || candidate->document_node != target->id) continue;
                        if (candidate->kind != ROUTE_COORDINATE && candidate->kind != ROUTE_NORMAL &&
                            candidate->definition == UINT32_MAX && candidate->interpolator == UINT32_MAX) break;
                        const uint64_t id = ((uint64_t)(candidate->scope+runtime->scope_base)<<32U) |
                            (candidate->source+1U);
                        if (host != NULL && !scene_wide && !sulfur_execution_policy_allows(host,SULFUR_EXECUTION_SCENE,NULL,id)) break;
                        size_t slot = 0;
                        while (slot < access->count && access->references[slot] != n) ++slot;
                        if (slot == access->count) allocated = script_add_reference(access,n);
                        break;
                    }
                }
            }
        }
        access->hierarchy = access->direct && local.allow_hierarchy && (host == NULL ||
            sulfur_execution_policy_allows(host,SULFUR_EXECUTION_SUBSYSTEM,"x3d.hierarchy",0));
        if (access->count != 0 || access->hierarchy)
            grants[grant_count++] = (sulfur_execution_grant){.access = SULFUR_EXECUTION_SCENE,.identity = 0};
    }
    policy.grants = grants;
    policy.grant_count = grant_count;
    local.policy = &policy;
    sulfur_status status = allocated ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_embed_binding binding = {.name = "__sulfur_sai",.kind = SULFUR_EMBED_BIND_FUNCTION,
        .as.function = {script_access_call,access}};
    if (allow_broker) {
        const sulfur_embed_value_kind args[] = {SULFUR_EMBED_STRING,SULFUR_EMBED_ARRAY};
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_embed_sandbox_broker_create(&policy,&access->broker);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_embed_sandbox_broker_add(access->broker,&binding,args,2,SULFUR_EMBED_SANDBOX_ANY_VALUE);
    }
    for (size_t i = 0; i < access->count && status == SULFUR_STATUS_SUCCESS; ++i)
        status = script_token(access,i+1,&access->reference_tokens[i]);
    size_t used = 0;
    for (; used < count && status == SULFUR_STATUS_SUCCESS; ++used) {
        const sulfur_x3d_field_definition *field = &fields[used];
        values[used][0] = embed_string(field->name);
        values[used][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = field->access};
        rows[used] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {values[used],4}};
        const bool single_node = field->type == SULFUR_X3D_SFNODE;
        const bool multi_node = field->type == SULFUR_X3D_MFNODE;
        values[used][3] = embed_string(x3d_field_type_name(field->type));
        if (single_node || multi_node) {
            const size_t references = field_count[used];
            if (!script_grow((void **)&node_values,&node_value_capacity,sizeof(*node_values),references)) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                continue;
            }
            for (size_t n = 0; n < references; ++n)
                node_values[n] = access->reference_tokens[field_references[field_start[used]+n]-1];
            if (multi_node || references != 0) {
                const sulfur_embed_value base = single_node ? node_values[0] :
                    (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {node_values,references}};
                status = sulfur_embed_value_retain(&base,&values[used][2]);
            }
            continue;
        }
        const sulfur_x3d_field *initial = sulfur_x3d_find_field(document,node->document_node,field->name);
        if (initial == NULL && field->access != SULFUR_X3D_INPUT_ONLY && field->access != SULFUR_X3D_OUTPUT_ONLY) {
            const sulfur_x3d_node *decl = script_field_declaration(document,source,field->name);
            if (decl != NULL) initial = sulfur_x3d_find_field(document,decl->id,"value");
        }
        status = script_default(field,initial != NULL ? initial->raw : NULL,&values[used][2]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct x3d_runtime_node *state = &runtime->nodes[index];
        const sulfur_x3d_field *authored_urls = sulfur_x3d_find_field(document,node->document_node,"url");
        const size_t url_count = state->script_replaced ? state->script_url_count :
            authored_urls != NULL ? authored_urls->count : 0;
        sulfur_embed_value *urls = calloc(url_count != 0 ? url_count : 1,sizeof(*urls));
        if (urls == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        const char *cursor = state->script_urls;
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < url_count; ++i) {
            urls[i] = embed_string(state->script_replaced ? cursor : authored_urls->value.strings[i]);
            if (state->script_replaced) cursor += urls[i].as.string.size+1;
        }
        values[count][0] = embed_string("url");
        values[count][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = SULFUR_X3D_INPUT_OUTPUT};
        values[count][2] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {urls,url_count}};
        values[count][3] = embed_string("MFString");
        rows[count] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {values[count],4}};
        if (node->major >= 4) {
            values[count+1][0] = embed_string("load");
            values[count+1][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = SULFUR_X3D_INPUT_OUTPUT};
            values[count+1][2] = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,.as.boolean = state->script_loading_enabled};
            values[count+1][3] = embed_string("SFBool");
            rows[count+1] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {values[count+1],4}};
        }
        sulfur_embed_value names[SULFUR_X3D_MFIMAGE+5][2], constants[SULFUR_X3D_MFIMAGE+5];
        const char *const access_names[] = {"initializeOnly","inputOnly","outputOnly","inputOutput"};
        for (unsigned i = 0; i < sizeof(constants)/sizeof(*constants); ++i) {
            const char *name = i < SULFUR_X3D_MFIMAGE ? x3d_field_type_name((sulfur_x3d_field_type)(i+1)) :
                i == SULFUR_X3D_MFIMAGE ? "X3DNode" : access_names[i-SULFUR_X3D_MFIMAGE-1];
            const unsigned number = i < SULFUR_X3D_MFIMAGE ? i+1 :
                i == SULFUR_X3D_MFIMAGE ? X3D_NODE_CONSTANT : X3D_ACCESS_CONSTANT+i-SULFUR_X3D_MFIMAGE-1;
            names[i][0] = embed_string(name);
            names[i][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = number};
            constants[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {names[i],2}};
        }
        const sulfur_embed_value environment[] = {
            {.kind = SULFUR_EMBED_ARRAY,.as.array = {rows,count+1+(node->major >= 4)}},
            {.kind = SULFUR_EMBED_ARRAY,.as.array = {constants,sizeof(constants)/sizeof(*constants)}},
        };
        const sulfur_embed_value data = {.kind = SULFUR_EMBED_ARRAY,.as.array = {environment,2}};
        if (status == SULFUR_STATUS_SUCCESS)
            status = x3d_script_create(&local,x3d_internal_runtime_script_source(runtime,index),
                x3d_document_node_source(document,node->document_node),runtime->root->allow_script,runtime->root->script_permission_user,
                &data,allow_broker ? &binding : NULL,access->broker,runtime->events,index,time,&runtime->nodes[index].script);
        free(urls);
    }
    for (size_t i = 0; i < used; ++i) sulfur_embed_value_release(&values[i][2]);
    free(values);
    free(rows);
    free(field_start);
    free(field_count);
    free(field_references);
    free(node_values);
    if (status == SULFUR_STATUS_SUCCESS) runtime->nodes[index].script_access = access;
    else {
        for (size_t i = 0; i < access->count; ++i) sulfur_embed_value_release(&access->reference_tokens[i]);
        sulfur_embed_sandbox_broker_destroy(access->broker);
        free(access->references);
        free(access->reference_tokens);
        free(access);
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->nodes[index].script_state_pending) {
        status = x3d_script_set_state(runtime->nodes[index].script,&runtime->nodes[index].script_state);
        runtime->nodes[index].script_state_pending = false;
    }
    return status;
}

void x3d_internal_cancel_script_job(struct x3d_runtime_node *state)
{
    sulfur_x3d_inline_job_cancel(state->script_job);
    sulfur_x3d_inline_job_destroy(state->script_job);
    state->script_job = NULL;
    state->script_job_ready = false;
}

static sulfur_status defer_script_url(sulfur_x3d_runtime *runtime,struct x3d_runtime_node *state,
    const struct x3d_event_value *value)
{
    sulfur_x3d_runtime *root = runtime->root;
    if (value->bytes > MAX_SCRIPT_BYTES-root->script_replacement_bytes+state->script_url_bytes)
        return SULFUR_STATUS_INVALID_RANGE;
    char *urls = value->bytes != 0 ? malloc(value->bytes) : NULL;
    if (value->bytes != 0 && urls == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (urls != NULL) memcpy(urls,value->strings,value->bytes);
    free(state->script_urls);
    root->script_replacement_bytes = root->script_replacement_bytes-state->script_url_bytes+value->bytes;
    state->script_urls = urls;
    state->script_url_count = value->count;
    state->script_url_bytes = value->bytes;
    state->script_deferred_url = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_update_script_url(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const struct x3d_event_value *value)
{
    if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    if (runtime->root->script_config.worker_path == NULL || runtime->root->shutting_down_scripts)
        return SULFUR_STATUS_SUCCESS;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    if (!state->script_loading_enabled) return defer_script_url(runtime,state,value);
    struct x3d_inline_budget *budget = runtime->root->inline_budget;
    sulfur_x3d_inline_job *job = NULL;
    if (value->count != 0) {
        const bool replace_untaken_job = state->script_job_ready;
        if (!replace_untaken_job &&
            atomic_load_explicit(&budget->script_jobs,memory_order_relaxed) >= runtime->root->script_worker_limit)
            return SULFUR_STATUS_RESOURCE_BUSY;
        job = calloc(1,sizeof(*job));
        if (job == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        atomic_init(&job->references,1);
        atomic_init(&job->cancelled,false);
        const char *base = x3d_document_node_source(node->script_document,node->document_node);
        job->base = strdup(base != NULL ? base : "");
        job->urls = malloc(value->bytes);
        if (job->base == NULL || job->urls == NULL) {
            sulfur_x3d_inline_job_destroy(job);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(job->urls,value->strings,value->bytes);
        job->count = value->count;
        job->url_bytes = value->bytes;
        job->index = index;
        job->scope_base = runtime->scope_base;
        job->script = true;
        x3d_internal_cancel_script_job(state);
        job->budget = budget;
        atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
        atomic_fetch_add_explicit(&budget->script_jobs,1,memory_order_relaxed);
    }
    x3d_internal_cancel_script_job(state);
    x3d_internal_release_script_sources(state->script_next);
    state->script_next = NULL;
    runtime->root->script_replacement_bytes -= state->script_next_bytes;
    state->script_next_bytes = 0;
    state->script_reload_ready = job == NULL;
    if (job == NULL) {
        free(state->script_urls);
        state->script_urls = NULL;
        state->script_url_count = 0;
        runtime->root->script_replacement_bytes -= state->script_url_bytes;
        state->script_url_bytes = 0;
    }
    state->script_job = job;
    state->script_job_ready = job != NULL;
    state->script_deferred_url = false;
    x3d_script_shutdown(state->script,time);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_update_script_load(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool enabled)
{
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (state->script_loading_enabled == enabled) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!enabled) {
        const sulfur_x3d_inline_job *job = state->script_job;
        if (job != NULL) status = defer_script_url(runtime,state,&(const struct x3d_event_value){
            .strings = job->urls,.count = job->count,.bytes = job->url_bytes});
        if (status != SULFUR_STATUS_SUCCESS) return status;
        x3d_internal_cancel_script_job(state);
        x3d_script_shutdown(state->script,time);
        state->script_started = false;
        state->script_loading_enabled = false;
        return SULFUR_STATUS_SUCCESS;
    }
    state->script_loading_enabled = true;
    if (state->script_deferred_url) {
        status = x3d_internal_update_script_url(runtime,index,time,&(const struct x3d_event_value){
            .strings = state->script_urls,.count = state->script_url_count,.bytes = state->script_url_bytes});
    } else if (!node->script_load && node->script_source == NULL && !state->script_replaced) {
        const sulfur_x3d_field *urls = sulfur_x3d_find_field(node->document,node->document_node,"url");
        if (urls != NULL && urls->count != 0) {
            char packed[X3D_URL_BYTES];
            size_t bytes = 0;
            if (urls->count > X3D_URL_COUNT) status = SULFUR_STATUS_INVALID_RANGE;
            for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < urls->count; ++i) {
                size_t length = strnlen(urls->value.strings[i],sizeof(packed)-bytes);
                if (length == sizeof(packed)-bytes) status = SULFUR_STATUS_INVALID_RANGE;
                else {
                    memcpy(packed+bytes,urls->value.strings[i],length+1);
                    bytes += length+1;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS)
                status = x3d_internal_update_script_url(runtime,index,time,&(const struct x3d_event_value){
                    .strings = packed,.count = urls->count,.bytes = bytes});
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) state->script_loading_enabled = false;
    return status;
}

void x3d_internal_pump_scripts(sulfur_x3d_runtime *runtime,double time,double cascade_time,uint64_t input_order,bool allow_processed)
{
    sulfur_x3d_runtime *root = runtime->root;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->script_document == NULL) continue;
        struct x3d_runtime_node *state = &runtime->nodes[i];
        const bool active = !runtime->retiring_scripts && x3d_internal_active_scope(runtime,node->scope);
        if (!active) {
            x3d_script_shutdown(state->script,root->time);
            x3d_internal_cancel_script_job(state);
            state->script_started = false;
        }
        if (state->script == NULL && state->script_reload_ready) {
            x3d_internal_release_script_sources(state->script_override);
            root->script_replacement_bytes -= state->script_source_bytes;
            state->script_source_bytes = state->script_next_bytes;
            state->script_next_bytes = 0;
            state->script_override = state->script_next;
            state->script_next = NULL;
            state->script_reload_ready = false;
            state->script_replaced = true;
            state->script_started = false;
        }
        const x3d_script_source *source = x3d_internal_runtime_script_source(runtime,i);
        if (active && state->script_loading_enabled && source != NULL && state->script_job == NULL && state->script == NULL &&
            !state->script_started && !root->shutting_down_scripts) {
            state->script_started = true;
            const sulfur_status status = root->scripts < root->script_worker_limit ?
                start_script(runtime,i,time) : SULFUR_STATUS_RESOURCE_BUSY;
            if (status == SULFUR_STATUS_SUCCESS) ++root->scripts;
            else x3d_internal_report_script(runtime,i,SULFUR_X3D_DIAGNOSTIC_DEPENDENCY,NULL,source->file,sulfur_status_string(status));
        }
        x3d_script_pump(state->script,cascade_time,input_order,allow_processed,
            !active || root->shutting_down_scripts ? NULL : script_output,report_script_result,runtime);
        if (!x3d_script_pending(state->script) && !x3d_script_available(state->script)) x3d_internal_destroy_script_state(state);
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        if (state->mounted != NULL) x3d_internal_pump_scripts(state->mounted,time,cascade_time,input_order,allow_processed);
        if (state->retiring != NULL) {
            x3d_internal_pump_scripts(state->retiring,time,cascade_time,input_order,allow_processed);
            if (!sulfur_x3d_runtime_scripts_pending(state->retiring)) {
                sulfur_x3d_runtime_destroy(state->retiring);
                state->retiring = NULL;
            }
        }
    }
}

double x3d_internal_script_cascade_time(const sulfur_x3d_runtime *runtime)
{
    double time = INFINITY;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        time = fmin(time,x3d_script_cascade_time(runtime->nodes[i].script));
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) time = fmin(time,x3d_internal_script_cascade_time(mounted));
    }
    return time;
}

uint64_t x3d_internal_script_input_order(const sulfur_x3d_runtime *runtime,double time)
{
    uint64_t order = UINT64_MAX;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const uint64_t candidate = x3d_script_input_order(runtime->nodes[i].script,time);
        if (candidate < order) order = candidate;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) {
            const uint64_t candidate = x3d_internal_script_input_order(mounted,time);
            if (candidate < order) order = candidate;
        }
    }
    return order;
}

bool x3d_internal_script_callbacks_pending(const sulfur_x3d_runtime *runtime,double time,bool preparing)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const x3d_script *script = runtime->nodes[i].script;
        if (preparing ? x3d_script_preparing(script) : x3d_script_ordinary_pending(script,time)) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && x3d_internal_script_callbacks_pending(mounted,time,preparing)) return true;
    }
    return false;
}

bool sulfur_x3d_runtime_scripts_pending(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root->script_config.worker_path == NULL) return false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->script_document != NULL &&
            (x3d_script_pending(runtime->nodes[i].script) ||
                (!runtime->retiring_scripts && x3d_internal_active_scope(runtime,node->scope) &&
                    !runtime->root->shutting_down_scripts && (state->script_reload_ready ||
                    (state->script_loading_enabled && state->script_job == NULL && !state->script_started &&
                        x3d_internal_runtime_script_source(runtime,i) != NULL))))) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        if (sulfur_x3d_runtime_scripts_pending(state->mounted) || state->retiring != NULL) return true;
    }
    return false;
}

bool sulfur_x3d_runtime_scripts_initializing(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root->script_config.worker_path == NULL) return false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->script_document != NULL && state->script_loading_enabled && x3d_internal_active_scope(runtime,node->scope) &&
            (x3d_script_initializing(runtime->nodes[i].script) ||
                (!runtime->root->shutting_down_scripts &&
                (state->script_next != NULL || (state->script_job == NULL && !state->script_started &&
                    x3d_internal_runtime_script_source(runtime,i) != NULL))))) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        if (sulfur_x3d_runtime_scripts_initializing(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted)) return true;
    return false;
}

static void collect_script_stats(const sulfur_x3d_runtime *runtime,sulfur_x3d_script_stats *stats)
{
    if (runtime == NULL) return;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->script_document == NULL || !x3d_internal_active_scope(runtime,node->scope)) continue;
        ++stats->declared;
        if (!state->script_loading_enabled) continue;
        if (state->script_job != NULL) ++stats->loading;
        if (x3d_script_initializing(state->script)) ++stats->initializing;
        else if (x3d_script_available(state->script)) {
            ++stats->initialized;
            if (x3d_script_pending(state->script)) ++stats->running;
        } else if (state->script_job == NULL) {
            if (runtime->root->script_config.worker_path == NULL || x3d_internal_runtime_script_source(runtime,i) == NULL)
                ++stats->unavailable;
            else if (state->script_started) ++stats->failed;
            else ++stats->initializing;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        collect_script_stats(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted,stats);
}

sulfur_x3d_script_stats sulfur_x3d_runtime_script_stats(const sulfur_x3d_runtime *runtime)
{
    sulfur_x3d_script_stats stats = {0};
    collect_script_stats(runtime,&stats);
    return stats;
}

bool sulfur_x3d_runtime_scripts_prepares_events(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root->script_config.worker_path == NULL) return false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        if (x3d_script_prepares(runtime->nodes[i].script) &&
            x3d_internal_active_scope(runtime,runtime->model->route_nodes[i].scope)) return true;
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        if (sulfur_x3d_runtime_scripts_prepares_events(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted)) return true;
    return false;
}

bool x3d_internal_request_scripts_prepare(sulfur_x3d_runtime *runtime,double time)
{
    bool requested = false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        if (x3d_internal_active_scope(runtime,runtime->model->route_nodes[i].scope))
            requested |= x3d_script_request_prepare(runtime->nodes[i].script,time);
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) requested |= x3d_internal_request_scripts_prepare(mounted,time);
    }
    return requested;
}

sulfur_status sulfur_x3d_runtime_enable_scripts_with_permission(sulfur_x3d_runtime *runtime,
    const sulfur_x3d_script_configuration *config, sulfur_x3d_script_permission_function allow_script, void *permission_user)
{
    if (runtime == NULL || runtime->root != runtime || config == NULL ||
        config->worker_path == NULL || config->worker_path[0] == '\0' ||
#ifdef _WIN32
        !((config->worker_path[0] >= 'A' && config->worker_path[0] <= 'Z') ||
          (config->worker_path[0] >= 'a' && config->worker_path[0] <= 'z') ||
          config->worker_path[0] == '/' || config->worker_path[0] == '\\') ||
#else
        config->worker_path[0] != '/' ||
#endif
        config->request_timeout_ns > UINT64_C(60000000000) ||
        (config->event_loop != NULL && !sulfur_event_loop_is_owner_thread(config->event_loop)) ||
        (config->resource_count != 0 && config->resources == NULL) || config->resource_count > 64)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (runtime->initialized || runtime->script_config.worker_path != NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_execution_policy *policy = NULL;
    if (config->policy != NULL) {
        if (config->policy->mode != SULFUR_EXECUTION_SANDBOXED) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_status status = sulfur_execution_policy_copy(config->policy,&policy);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    size_t bytes = config->resource_count*sizeof(sulfur_x3d_script_resource);
    if (policy != NULL && config->resource_count > policy->limits.resources) {
        sulfur_execution_policy_destroy(policy);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0; i < config->resource_count; ++i) {
        const sulfur_x3d_script_resource *entry = &config->resources[i];
        if (entry->identity == 0 || entry->data == NULL || entry->size == 0 || entry->size > (32U << 10) ||
            (policy != NULL && !sulfur_execution_policy_allows(policy,SULFUR_EXECUTION_RESOURCE,NULL,entry->identity))) {
            sulfur_execution_policy_destroy(policy);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        bytes += entry->size;
    }
    sulfur_x3d_script_resource *resources = bytes != 0 ? malloc(bytes) : NULL;
    char *path = strdup(config->worker_path);
    if (path == NULL || (bytes != 0 && resources == NULL)) {
        free(resources);
        free(path);
        sulfur_execution_policy_destroy(policy);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (resources != NULL) {
        unsigned char *data = (unsigned char *)(resources+config->resource_count);
        for (size_t i = 0; i < config->resource_count; ++i) {
            resources[i] = config->resources[i];
            memcpy(data,resources[i].data,resources[i].size);
            resources[i].data = data;
            data += resources[i].size;
        }
    }
    runtime->script_config = *config;
    runtime->script_config.worker_path = path;
    runtime->script_config.policy = policy;
    runtime->script_config.resources = resources;
    runtime->allow_script = allow_script;
    runtime->script_permission_user = permission_user;
    runtime->script_worker_limit = policy == NULL || policy->limits.resources >= 16 ? 16 : policy->limits.resources;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_runtime_enable_scripts(sulfur_x3d_runtime *runtime,const sulfur_x3d_script_configuration *config)
{
    return sulfur_x3d_runtime_enable_scripts_with_permission(runtime,config,NULL,NULL);
}

const char *sulfur_x3d_runtime_script_error(const sulfur_x3d_runtime *runtime)
{
    return runtime == NULL || runtime->root->script_error[0] == '\0' ? NULL : runtime->root->script_error;
}

void x3d_internal_shutdown_scripts(sulfur_x3d_runtime *runtime,double time,bool retiring)
{
    runtime->retiring_scripts |= retiring;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        x3d_internal_cancel_script_job(&runtime->nodes[i]);
        x3d_script_shutdown(runtime->nodes[i].script,time);
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) x3d_internal_shutdown_scripts(mounted,time,retiring);
    }
}

void sulfur_x3d_runtime_shutdown_scripts(sulfur_x3d_runtime *runtime)
{
    if (runtime != NULL && !runtime->root->shutting_down_scripts) {
        runtime->root->shutting_down_scripts = true;
        x3d_internal_shutdown_scripts(runtime->root,runtime->root->time,false);
    }
}

sulfur_status x3d_internal_complete_script_load(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job)
{
    sulfur_x3d_runtime *root = runtime->root;
    struct x3d_runtime_node *state = &runtime->nodes[job->index];
    if (state->script_job != job) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = sulfur_x3d_inline_job_cancelled(job) ? SULFUR_STATUS_RESOURCE_BUSY : job->status;
    if (status == SULFUR_STATUS_SUCCESS &&
        job->url_bytes+job->script_bytes > MAX_SCRIPT_BYTES-root->script_replacement_bytes+state->script_url_bytes)
        status = SULFUR_STATUS_INVALID_RANGE;
    if (status == SULFUR_STATUS_SUCCESS) {
        state->script_next = job->scripts;
        state->script_next_bytes = job->script_bytes;
        job->scripts = NULL;
        free(state->script_urls);
        state->script_urls = job->urls;
        state->script_url_count = job->count;
        root->script_replacement_bytes -= state->script_url_bytes;
        root->script_replacement_bytes += job->url_bytes+job->script_bytes;
        state->script_url_bytes = job->url_bytes;
        job->urls = NULL;
    }
    if (status != SULFUR_STATUS_RESOURCE_BUSY) {
        x3d_internal_report_job_diagnostics(runtime, job, status == SULFUR_STATUS_SUCCESS);
        if (status != SULFUR_STATUS_SUCCESS && status != job->status)
            x3d_internal_report_script(runtime, job->index, SULFUR_X3D_DIAGNOSTIC_LIMIT, "url", job->base, sulfur_status_string(status));
    }
    state->script_reload_ready = true;
    state->script_job = NULL;
    state->script_job_ready = false;
    sulfur_x3d_inline_job_destroy(job);
    return status;
}

sulfur_status x3d_internal_load_script_urls(struct runtime_inline_resolution *resolution,const char *const *urls)
{
    sulfur_x3d_inline_job *job = resolution->job;
    x3d_script_source **slot = &job->scripts;
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    size_t kept = 0;
    for (size_t attempt = 0, i; kept < 8 && !x3d_internal_runtime_inline_cancelled(resolution) &&
        sulfur_asset_next_alternative(urls,job->count,SIZE_MAX,&attempt,&i);) {
        const char *body = x3d_internal_inline_ecmascript(urls[i]);
        const bool external = body == NULL;
        const char *name = job->base;
        size_t length = body != NULL ? strlen(body) : 0;
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        if (body == NULL && x3d_internal_other_script_language(urls[i])) {
            status = SULFUR_STATUS_UNSUPPORTED;
            x3d_internal_conversion_diagnostic(&job->diagnostic, SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE, NULL, "url",
                "Unsupported script language");
            x3d_internal_retain_job_diagnostic(job);
            continue;
        }
        bool retrieval = false;
        if (body == NULL) {
            status = x3d_internal_resolve_runtime_inline(job->base,urls[i],MAX_SCRIPT_SOURCE,resolution,&resource,&location);
            retrieval = status != SULFUR_STATUS_SUCCESS;
            if (status == SULFUR_STATUS_SUCCESS) {
                if (resource.size != 0 && memchr(resource.data,0,resource.size) == NULL) {
                    body = resource.data;
                    length = resource.size;
                    name = location.effective != NULL ? location.effective :
                        location.resolved != NULL ? location.resolved : urls[i];
                } else status = SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (body != NULL)
            status = x3d_internal_copy_script_source(&job->script_bytes,slot,body,length,strlen(name) < 1024 ? name : "X3D Script",
                external,location.effective != NULL ? location.effective : location.resolved);
        if (status != SULFUR_STATUS_SUCCESS) {
            x3d_internal_conversion_diagnostic(&job->diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING, NULL, "url",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
            x3d_internal_resource_diagnostic_url(&job->diagnostic, &location, urls[i]);
            x3d_internal_retain_job_diagnostic(job);
        }
        if (resource.release != NULL) resource.release(resource.data,resource.user);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
        if (*slot != NULL) {
            ++kept;
            slot = &(*slot)->next;
        }
    }
    return kept != 0 ? SULFUR_STATUS_SUCCESS : status;
}
