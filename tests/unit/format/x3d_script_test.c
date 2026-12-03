#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/x3d_static_scene.h>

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

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_time_sensor_script_session)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
