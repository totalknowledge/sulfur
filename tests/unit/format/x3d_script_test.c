#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/scene_document.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char scene[] =
    "<X3D profile='Immersive' version='4.0'><Scene>"
    "<TimeSensor DEF='Clock' cycleInterval='4' loop='true' startTime='1'/>"
    "<Transform DEF='Target'><Shape><Box/></Shape></Transform>"
    "<Script DEF='Persistent'>"
    "<field name='fraction' type='SFFloat' accessType='inputOnly'/>"
    "<field name='feedback' type='SFVec3f' accessType='inputOnly'/>"
    "<field name='excessive' type='SFBool' accessType='inputOnly'/>"
    "<field name='position' type='SFVec3f' accessType='outputOnly'/>"
    "<![CDATA[let ticks=0;"
    "function fraction(v,t){Browser.println('tick'+'x'.repeat(300));position=[++ticks,v,t];}"
    "function feedback(v){position=[v.x,v.y+1,v.z];}"
    "function excessive(){for(;;)Browser.println('quota');}]]>"
    "</Script>"
    "<Script DEF='Cleanup'><![CDATA[function shutdown(){Browser.println('shutdown');}]]></Script>"
    "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Persistent' toField='fraction'/>"
    "<ROUTE fromNode='Persistent' fromField='position' toNode='Target' toField='set_translation'/>"
    "<ROUTE fromNode='Persistent' fromField='position' toNode='Persistent' toField='feedback'/>"
    "</Scene></X3D>";

struct console {
    size_t ticks, quota, shutdowns;
};

static void print_console(double time, const char *text, void *user)
{
    (void)time;
    struct console *console = user;
    if (strncmp(text, "tick", 4) == 0) {
        ++console->ticks;
    } else if (strcmp(text, "quota") == 0) {
        ++console->quota;
    } else if (strcmp(text, "shutdown") == 0) {
        ++console->shutdowns;
    }
}

static void drain(sulfur_x3d_runtime *runtime, double time)
{
    assert_int_equal(sulfur_x3d_runtime_step(runtime, time, 1), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 2000 && sulfur_x3d_runtime_scripts_pending(runtime); ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime, time, 1), SULFUR_STATUS_SUCCESS);
        nanosleep(&(const struct timespec){.tv_nsec = 200000}, NULL);
    }
    assert_false(sulfur_x3d_runtime_scripts_pending(runtime));
}

static void test_time_sensor_script_session(void **unused)
{
    (void)unused;
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.enable_scripts = true;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(scene, sizeof(scene) - 1, "persistent.x3d",
        &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t script = sulfur_x3d_find_def(document, "Persistent")->id;
    sulfur_x3d_binding target;
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Target")->id, &target),
        SULFUR_STATUS_SUCCESS);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset, target.definition, UINT32_MAX);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model, instance, &runtime), SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker, sizeof(worker), "%s/%s/sulfur_embed_javascript_worker",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(worker));
    struct console console = {0};
    const sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_BINDING, .name = "__sulfur_sai"};
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.grants = &grant;
    policy.grant_count = 1;
    const sulfur_x3d_script_config scripts = {
        .worker_path = worker, .policy = &policy, .print = print_console, .print_user = &console};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime, &scripts), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime, true);
    for (size_t i = 0; i <= 300; ++i) {
        drain(runtime, 1.0 + (double)i / 16);
    }
    const char *error = sulfur_x3d_runtime_script_error(runtime);
    if (error != NULL) {
        print_error("%s\n", error);
    }
    assert_null(error);
    assert_true(console.ticks > 256);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, occurrence, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3], (double)console.ticks, 1e-6);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime, 1)->deliveries, console.ticks);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime, 2)->deliveries, console.ticks);

    assert_int_equal(sulfur_x3d_runtime_send(runtime, 0, script, "excessive", SULFUR_X3D_SFBOOL,
        (const double[]){1}, 1), SULFUR_STATUS_SUCCESS);
    drain(runtime, 20);
    error = sulfur_x3d_runtime_script_error(runtime);
    assert_non_null(error);
    assert_non_null(strstr(error, "request broker calls limit"));
    assert_int_equal(console.quota, 256);
    sulfur_x3d_runtime_shutdown_scripts(runtime);
    drain(runtime, 20);
    assert_int_equal(console.shutdowns, 1);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static const char root_origin[] = "https://trusted.test/root.x3d";
static const char inline_origin[] = "https://blocked.test/resolved/inline.x3d";
static const char redirected_script[] = "https://blocked.test/redirect.js";
static const char allowed_script[] = "https://trusted.test/fallback.js";

struct permission_observations {
    unsigned blocked_documents, blocked_resources, allowed_resources, executions;
};

static sulfur_status resolve_script_origin(const char *source, const char *reference, size_t maximum, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)user;
    static const char child[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Script><![CDATA[function initialize(){Browser.println('denied child');}]]></Script></Scene></X3D>";
    static const char bad[] = "function initialize(){Browser.println('denied script');}";
    static const char good[] = "function initialize(){Browser.println('allowed');}";
    if (strcmp(source, root_origin) != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *content;
    if (strcmp(reference, "inline.x3d") == 0) {
        content = child;
        location->effective = inline_origin;
    } else if (strcmp(reference, "redirect.js") == 0) {
        content = bad;
        location->resolved = "https://trusted.test/redirect.js";
        location->effective = redirected_script;
    } else if (strcmp(reference, "fallback.js") == 0) {
        content = good;
        location->resolved = allowed_script;
        location->effective = allowed_script;
    } else {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t length = strlen(content);
    if (length > maximum) return SULFUR_STATUS_INVALID_RANGE;
    *resource = (sulfur_asset_resource){.data = content, .size = length};
    return SULFUR_STATUS_SUCCESS;
}

static bool allow_script_origin(const char *document, const char *resource, void *user)
{
    struct permission_observations *seen = user;
    assert_non_null(document);
    if (strcmp(document, inline_origin) == 0) {
        ++seen->blocked_documents;
        return false;
    }
    assert_string_equal(document, root_origin);
    if (resource == NULL) return true;
    if (strcmp(resource, redirected_script) == 0) {
        ++seen->blocked_resources;
        return false;
    }
    assert_string_equal(resource, allowed_script);
    ++seen->allowed_resources;
    return true;
}

static void observe_script_origin(double time, const char *message, void *user)
{
    (void)time;
    struct permission_observations *seen = user;
    assert_string_equal(message, "allowed");
    ++seen->executions;
}

static void test_script_origins(void **unused)
{
    (void)unused;
    const char root[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Script url='&quot;redirect.js&quot; &quot;fallback.js&quot;'/>"
        "<Inline url='&quot;inline.x3d&quot;'/><Inline url='&quot;inline.x3d&quot;'/>"
        "</Scene></X3D>";
    sulfur_scene_document_config config;
    sulfur_scene_document_config_default(&config);
    config.retain_scripts = true;
    config.resolver.relative = resolve_script_origin;
    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_load_memory(root, sizeof(root)-1, root_origin, &config, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker, sizeof(worker), "%s/%s/sulfur_embed_javascript_worker",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(worker));
    struct permission_observations seen = {0};
    sulfur_scene_document_runtime_config runtime_config;
    sulfur_scene_document_runtime_config_default(&runtime_config);
    runtime_config.script_worker_path = worker;
    runtime_config.print = observe_script_origin;
    runtime_config.print_user = &seen;
    const sulfur_scene_document_script_permissions permissions = {.allow_script = allow_script_origin, .user = &seen};
    assert_int_equal(sulfur_scene_document_runtime_create_with_script_permissions(document, instance,
        &runtime_config, &permissions, &runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 1, 1), SULFUR_STATUS_SUCCESS);
    drain(sulfur_scene_document_runtime_get_x3d(runtime), 1);
    assert_int_equal(seen.blocked_documents, 2);
    assert_int_equal(seen.blocked_resources, 1);
    assert_int_equal(seen.allowed_resources, 1);
    assert_int_equal(seen.executions, 1);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static const char counting_scene[] =
    "<X3D profile='Immersive' version='4.0'><Scene>"
    "<TimeSensor DEF='Clock' cycleInterval='4' loop='true' startTime='1'/>"
    "<Transform DEF='Target'><Shape><Box/></Shape></Transform>"
    "<Script DEF='Counter'>"
    "<field name='count' type='SFInt32' accessType='initializeOnly' value='0'/>"
    "<field name='fraction' type='SFFloat' accessType='inputOnly'/>"
    "<field name='position' type='SFVec3f' accessType='outputOnly'/>"
    "<![CDATA[var history=[];class Tally{constructor(n){this.n=n;}}var tally=new Tally(0);"
    "function sulfur_capture_state(){return {tally:tally.n};}"
    "function sulfur_restore_state(saved){tally=new Tally(saved.tally);}"
    "function initialize(){Browser.println('init');}"
    "function fraction(v){count=count+1;history.push(count);tally.n+=2;position=[count,history.length,tally.n];}]]>"
    "</Script>"
    "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Counter' toField='fraction'/>"
    "<ROUTE fromNode='Counter' fromField='position' toNode='Target' toField='set_translation'/>"
    "</Scene></X3D>";

static void count_initializations(double time, const char *text, void *user)
{
    (void)time;
    if (strcmp(text, "init") == 0) ++*(size_t *)user;
}

static void document_drain(sulfur_scene_document_runtime *runtime, double time)
{
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, time, 1), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *x3d = sulfur_scene_document_runtime_get_x3d(runtime);
    for (size_t i = 0; i < 2000 && sulfur_x3d_runtime_scripts_pending(x3d); ++i) {
        assert_int_equal(sulfur_scene_document_runtime_step(runtime, time, 1), SULFUR_STATUS_SUCCESS);
        nanosleep(&(const struct timespec){.tv_nsec = 200000}, NULL);
    }
    assert_false(sulfur_x3d_runtime_scripts_pending(x3d));
}

static double translation(sulfur_scene_instance *instance, uint32_t occurrence, unsigned axis)
{
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, occurrence, &world, NULL), SULFUR_STATUS_SUCCESS);
    return world.m[3 + 4 * axis];
}

static double translation_x(sulfur_scene_instance *instance, uint32_t occurrence)
{
    return translation(instance, occurrence, 0);
}

static void test_runtime_state_restore(void **unused)
{
    (void)unused;
    sulfur_scene_document_config config;
    sulfur_scene_document_config_default(&config);
    config.retain_scripts = true;
    sulfur_scene_document *document;
    assert_int_equal(sulfur_scene_document_load_memory(counting_scene, sizeof(counting_scene) - 1, "counter.x3d",
        &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d *model = sulfur_scene_document_get_x3d(document);
    sulfur_x3d_binding target;
    sulfur_x3d_config parse;
    sulfur_x3d_config_default(&parse);
    sulfur_x3d_document *source;
    assert_int_equal(sulfur_x3d_document_load_memory(counting_scene, sizeof(counting_scene) - 1, "counter.x3d",
        &parse, NULL, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(source, "Target")->id, &target),
        SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(source);
    const uint32_t occurrence = sulfur_scene_next_occurrence(sulfur_scene_document_get_scene(document),
        target.definition, UINT32_MAX);
    char worker[4096];
    assert_true(snprintf(worker, sizeof(worker), "%s/%s/sulfur_embed_javascript_worker",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(worker));
    const sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_BINDING, .name = "__sulfur_sai"};
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.grants = &grant;
    policy.grant_count = 1;
    size_t first_initializations = 0, second_initializations = 0;
    sulfur_scene_document_runtime_config runtime_config;
    sulfur_scene_document_runtime_config_default(&runtime_config);
    runtime_config.script_worker_path = worker;
    runtime_config.script_policy = &policy;
    runtime_config.print = count_initializations;
    runtime_config.print_user = &first_initializations;

    sulfur_scene_instance *instance, *restored_instance;
    sulfur_scene_document_runtime *runtime, *restored;
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, &runtime_config, &runtime),
        SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i <= 16; ++i) document_drain(runtime, 1.0 + (double)i / 16);
    assert_null(sulfur_x3d_runtime_script_error(sulfur_scene_document_runtime_get_x3d(runtime)));
    assert_int_equal(first_initializations, 1);
    const double counted = translation_x(instance, occurrence);
    assert_true(counted > 8);

    sulfur_scene_state *state, *loaded;
    assert_int_equal(sulfur_scene_state_create(&state), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_capture_state(runtime, state), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_state_unsupported_count(state), 1);
    assert_non_null(strstr(sulfur_scene_state_unsupported(state, 0), "variable tally"));
    const void *bytes;
    size_t size;
    assert_int_equal(sulfur_scene_state_serialize(state, &bytes, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_state_deserialize(bytes, size, &loaded), SULFUR_STATUS_SUCCESS);

    runtime_config.print_user = &second_initializations;
    assert_int_equal(sulfur_scene_document_instance_create(document, &restored_instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, restored_instance, &runtime_config, &restored),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_restore_state(restored, loaded), SULFUR_STATUS_SUCCESS);
    document_drain(restored, 2.0);
    assert_null(sulfur_x3d_runtime_script_error(sulfur_scene_document_runtime_get_x3d(restored)));
    assert_int_equal(second_initializations, 0);
    assert_true(translation_x(restored_instance, occurrence) == counted);
    document_drain(restored, 2.0 + 1.0 / 16);
    document_drain(runtime, 2.0 + 1.0 / 16);
    assert_true(translation_x(restored_instance, occurrence) == counted + 1);
    assert_true(translation_x(instance, occurrence) == counted + 1);
    assert_true(translation(restored_instance, occurrence, 1) == counted + 1);
    assert_true(translation(restored_instance, occurrence, 2) == 2 * (counted + 1));

    sulfur_scene_state_destroy(loaded);
    sulfur_scene_state_destroy(state);
    sulfur_scene_document_runtime_destroy(restored);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(restored_instance);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void capture_line(double time, const char *text, void *user)
{
    (void)time;
    snprintf(user, 64, "%s", text);
}

static void test_direct_skin_coordinate(void **unused)
{
    (void)unused;
    static const char markup[] =
        "<X3D profile='Immersive' version='4.0'><Scene>"
        "<HAnimHumanoid DEF='Figure' name='Figure' version='2.0'>"
        "<HAnimJoint DEF='Root' containerField='skeleton' name='humanoid_root'/>"
        "<Coordinate DEF='Pts' containerField='skinCoord' point='1 2 3 4 5 6'/>"
        "</HAnimHumanoid>"
        "<Script DEF='Engine' directOutput='true'>"
        "<field name='humanoid' type='SFNode' accessType='initializeOnly'>"
        "<HAnimHumanoid USE='Figure'/></field>"
        "<![CDATA[function initialize(){var p=humanoid.skinCoord.point;"
        "Browser.println(p.length+' '+p[0].x+' '+p[1].z);}]]>"
        "</Script></Scene></X3D>";
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.enable_scripts = true;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(markup, sizeof(markup) - 1, "skin.x3d",
        &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model, instance, &runtime), SULFUR_STATUS_SUCCESS);
    char worker[4096], line[64] = "";
    assert_true(snprintf(worker, sizeof(worker), "%s/%s/sulfur_embed_javascript_worker",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(worker));
    const sulfur_x3d_script_config scripts = {.worker_path = worker, .print = capture_line, .print_user = line};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime, &scripts), SULFUR_STATUS_SUCCESS);
    drain(runtime, 1);
    const char *error = sulfur_x3d_runtime_script_error(runtime);
    if (error != NULL) print_error("%s\n", error);
    assert_null(error);
    assert_string_equal(line, "2 1 6");
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_color_array_interpolation(void **unused)
{
    (void)unused;
    static const char markup[] =
        "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Script DEF='Colors'>"
        "<field name='dawn' type='MFColor' accessType='initializeOnly' value='1 0 0 0 1 0'/>"
        "<field name='day' type='MFColor' accessType='initializeOnly' value='0 0 1 0 0 1'/>"
        "<![CDATA[function initialize(){var f=0.5;"
        "var mixed=dawn[0]+(day[0]-dawn[0])*f;"
        "Browser.println(mixed.r+' '+mixed.g+' '+mixed.b);}]]>"
        "</Script></Scene></X3D>";
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.enable_scripts = true;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(markup, sizeof(markup) - 1, "colors.x3d",
        &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model, instance, &runtime), SULFUR_STATUS_SUCCESS);
    char worker[4096], line[64] = "";
    assert_true(snprintf(worker, sizeof(worker), "%s/%s/sulfur_embed_javascript_worker",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(worker));
    const sulfur_x3d_script_config scripts = {.worker_path = worker, .print = capture_line, .print_user = line};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime, &scripts), SULFUR_STATUS_SUCCESS);
    drain(runtime, 1);
    const char *error = sulfur_x3d_runtime_script_error(runtime);
    if (error != NULL) print_error("%s\n", error);
    assert_null(error);
    assert_string_equal(line, "0.5 0 0.5");
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_time_sensor_script_session),
        cmocka_unit_test(test_script_origins), cmocka_unit_test(test_runtime_state_restore),
        cmocka_unit_test(test_direct_skin_coordinate),
        cmocka_unit_test(test_color_array_interpolation)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
