#include <sulfur/audio/graph.h>
#include <sulfur/math.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>

#ifdef __linux__
static unsigned calloc_failure_countdown;

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (calloc_failure_countdown > 0U && --calloc_failure_countdown == 0U) {
        return NULL;
    }
    return __real_calloc(count, size);
}
#endif

enum {
    RATE = 48000,
};

static sulfur_audio_format mono_format(void)
{
    return (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = RATE,
        .channel_count = 1U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER},
    };
}

static sulfur_audio_format stereo_format(void)
{
    return (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = RATE,
        .channel_count = 2U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
    };
}

static sulfur_audio_graph *create_graph(sulfur_audio_format format, size_t nodes, size_t connections)
{
    sulfur_audio_graph_description desc = {
        .format = format,
        .node_capacity = nodes,
        .connection_capacity = connections,
    };
    sulfur_audio_graph *graph = NULL;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_SUCCESS);
    return graph;
}

static sulfur_audio_node *output_of(sulfur_audio_graph *graph)
{
    sulfur_audio_node *output = NULL;
    assert_int_equal(sulfur_audio_graph_get_output(graph, &output), SULFUR_STATUS_SUCCESS);
    return output;
}

static float ramp_value(size_t frame)
{
    return (float)(frame % 1000U) / 1000.0f;
}

static sulfur_audio_sound *ramp_sound(size_t frames, float scale)
{
    float *samples = malloc(frames * sizeof(float));
    assert_non_null(samples);
    for (size_t frame = 0U; frame < frames; frame++) {
        samples[frame] = ramp_value(frame) * scale;
    }
    sulfur_audio_buffer_view view = {.format = mono_format(), .planes = {samples}, .frames = frames};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    free(samples);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static void render_mono(sulfur_audio_graph *graph, uint64_t frame, float *samples, size_t frames)
{
    sulfur_audio_buffer_view view = {.format = mono_format(), .planes = {samples}, .frames = frames};
    assert_int_equal(sulfur_audio_graph_render(graph, frame, &view), SULFUR_STATUS_SUCCESS);
}

static void test_graph_contract(void **state)
{
    (void)state;
    sulfur_audio_graph_description desc = {.format = stereo_format(), .node_capacity = 4U, .connection_capacity = 4U};
    sulfur_audio_graph *graph = NULL;
    assert_int_equal(sulfur_audio_graph_create(NULL, &graph), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create(&desc, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    desc.node_capacity = 0U;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(graph);
    desc.node_capacity = 4U;
    desc.channel_capacity = SULFUR_AUDIO_MAX_CHANNELS + 1U;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_INVALID_ARGUMENT);
    desc.channel_capacity = 0U;
    desc.format.sample_rate = 0U;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_INVALID_ARGUMENT);
    desc.format = stereo_format();
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_SUCCESS);

    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_graph_get_format(graph, &format), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&format, &desc.format));
    sulfur_audio_node_information info;
    assert_int_equal(sulfur_audio_node_get_information(output_of(graph), &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_OUTPUT);
    assert_int_equal(info.input_count, 1U);
    assert_int_equal(info.output_count, 0U);

    float silence[2 * 300];
    memset(silence, 0x7f, sizeof(silence));
    sulfur_audio_buffer_view view = {.format = stereo_format(), .planes = {silence}, .frames = 300U};
    assert_int_equal(sulfur_audio_graph_render(graph, 0U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t index = 0U; index < 600U; index++) {
        assert_true(silence[index] == 0.0f);
    }
    view.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_graph_render(graph, 0U, &view), SULFUR_STATUS_UNSUPPORTED);
    view.format = mono_format();
    assert_int_equal(sulfur_audio_graph_render(graph, 0U, &view), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_graph_render(NULL, 0U, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_get_output(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_get_information(NULL, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_graph_destroy(NULL);
}

static void test_sound_reaches_output(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 4U, 4U);
    sulfur_audio_sound *first = ramp_sound(4000U, 1.0f);
    sulfur_audio_sound *second = ramp_sound(4000U, 0.5f);
    sulfur_audio_node *first_node = NULL;
    sulfur_audio_node *second_node = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, first, &first_node), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_sound(graph, second, &second_node), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(first_node, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_SOUND);
    assert_int_equal(info.input_count, 0U);
    assert_int_equal(info.output_count, 1U);
    sulfur_audio_node *output = output_of(graph);
    assert_int_equal(sulfur_audio_node_connect(first_node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(second_node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(first_node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);

    float samples[1000];
    size_t sizes[] = {100U, 200U, 1U, 127U, 572U};
    uint64_t frame = 0U;
    for (size_t part = 0U; part < sizeof(sizes) / sizeof(sizes[0]); part++) {
        render_mono(graph, frame, samples, sizes[part]);
        for (size_t index = 0U; index < sizes[part]; index++) {
            assert_float_equal(samples[index], ramp_value((size_t)frame + index) * 1.5f, 1e-6f);
        }
        frame += sizes[part];
    }

    assert_int_equal(sulfur_audio_node_disconnect(second_node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_disconnect(second_node, 0U, output, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    render_mono(graph, frame, samples, 300U);
    for (size_t index = 0U; index < 300U; index++) {
        float scale = frame + index < 1024U ? 1.5f : 1.0f;
        assert_float_equal(samples[index], ramp_value((size_t)frame + index) * scale, 1e-6f);
    }
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(first);
    sulfur_audio_sound_destroy(second);
}

static void test_connection_rules(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 3U, 1U);
    sulfur_audio_graph *other = create_graph(mono_format(), 1U, 1U);
    sulfur_audio_sound *sound = ramp_sound(256U, 1.0f);
    sulfur_audio_node *node = NULL;
    sulfur_audio_node *spare = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &node), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &spare), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *output = output_of(graph);
    assert_int_equal(sulfur_audio_node_connect(node, 1U, output, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_connect(node, 0U, output, 1U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_connect(output, 0U, node, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_connect(node, 0U, output_of(other), 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_connect(NULL, 0U, output, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_disconnect(node, 0U, NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_connect(node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(spare, 0U, output, 0U), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_audio_node_disconnect(node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(spare, 0U, output, 0U), SULFUR_STATUS_RESOURCE_BUSY);
    float samples[16];
    render_mono(graph, 0U, samples, 16U);
    assert_int_equal(sulfur_audio_node_connect(spare, 0U, output, 0U), SULFUR_STATUS_SUCCESS);

    sulfur_audio_sound *wide = NULL;
    sulfur_audio_format format = mono_format();
    format.sample_rate = 44100U;
    sulfur_audio_resource *resource = NULL;
    float one = 1.0f;
    sulfur_audio_buffer_view view = {.format = format, .planes = {&one}, .frames = 1U};
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_create(resource, &wide), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_sound(graph, wide, &node), SULFUR_STATUS_UNSUPPORTED);
    assert_null(node);
    sulfur_audio_node *last = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &last), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &node), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_audio_graph_create_sound(NULL, sound, &node), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_sound_destroy(wide);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_graph_destroy(other);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}

static void test_command_capacity(void **state)
{
    (void)state;
    sulfur_audio_graph_description desc = {
        .format = mono_format(),
        .node_capacity = 4U,
        .connection_capacity = 4U,
        .command_capacity = 2U,
    };
    sulfur_audio_graph *graph = NULL;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = ramp_sound(512U, 1.0f);
    sulfur_audio_node *node = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &node), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *blocked = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &blocked), SULFUR_STATUS_RESOURCE_BUSY);
    assert_null(blocked);
    float samples[64];
    render_mono(graph, 0U, samples, 64U);
    assert_int_equal(sulfur_audio_node_connect(node, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 64U, samples, 64U);
    for (size_t index = 0U; index < 64U; index++) {
        assert_true(samples[index] == 0.0f);
    }
    render_mono(graph, 128U, samples, 64U);
    for (size_t index = 0U; index < 64U; index++) {
        assert_float_equal(samples[index], ramp_value(128U + index), 1e-6f);
    }
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}

static void test_graph_as_sound(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_sound *inner = ramp_sound(2000U, 1.0f);
    sulfur_audio_node *node = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, inner, &node), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(node, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_format format = mono_format();
    sulfur_audio_sound *outer = NULL;
    assert_int_equal(sulfur_audio_sound_create_generator(&format, sulfur_audio_graph_generate, graph, &outer),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_gain(outer, 2.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(outer, 100U), SULFUR_STATUS_SUCCESS);
    float samples[400];
    sulfur_audio_buffer_view view = {.format = mono_format(), .planes = {samples}, .frames = 400U};
    assert_int_equal(sulfur_audio_sound_render(outer, 0U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t index = 0U; index < 100U; index++) {
        assert_true(samples[index] == 0.0f);
    }
    for (size_t index = 100U; index < 400U; index++) {
        assert_float_equal(samples[index], 2.0f * ramp_value(index - 100U), 1e-6f);
    }
    size_t generated = 1U;
    assert_int_equal(sulfur_audio_graph_generate(graph, 0U, &view, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_generate(NULL, 0U, &view, &generated), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(generated, 0U);
    sulfur_audio_sound_destroy(outer);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(inner);
}


static sulfur_audio_node *started_constant(sulfur_audio_graph *graph, float offset)
{
    sulfur_audio_node *node = NULL;
    assert_int_equal(sulfur_audio_graph_create_constant(graph, &node), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(node, SULFUR_AUDIO_PARAM_OFFSET, offset), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_start(node, 0U), SULFUR_STATUS_SUCCESS);
    return node;
}

static sulfur_audio_sound_state node_state(const sulfur_audio_node *node)
{
    sulfur_audio_sound_state state = 0;
    assert_int_equal(sulfur_audio_node_get_state(node, &state), SULFUR_STATUS_SUCCESS);
    return state;
}

static void test_node_lifecycle(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_node *output = output_of(graph);
    sulfur_audio_node *constant = NULL;
    assert_int_equal(sulfur_audio_graph_create_constant(graph, &constant), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(constant, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_CONSTANT);
    assert_int_equal(sulfur_audio_node_connect(constant, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(node_state(constant), SULFUR_AUDIO_SOUND_STOPPED);
    assert_int_equal(sulfur_audio_node_stop(constant, 10U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_start(constant, 200U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_stop(constant, 300U), SULFUR_STATUS_SUCCESS);

    float samples[512];
    render_mono(graph, 0U, samples, 128U);
    assert_int_equal(node_state(constant), SULFUR_AUDIO_SOUND_SCHEDULED);
    render_mono(graph, 128U, samples + 128U, 128U);
    assert_int_equal(node_state(constant), SULFUR_AUDIO_SOUND_PLAYING);
    render_mono(graph, 256U, samples + 256U, 256U);
    assert_int_equal(node_state(constant), SULFUR_AUDIO_SOUND_STOPPED);
    for (size_t index = 0U; index < 512U; index++) {
        assert_true(samples[index] == (index >= 200U && index < 300U ? 1.0f : 0.0f));
    }

    sulfur_audio_sound *sound = ramp_sound(64U, 1.0f);
    sulfur_audio_node *sound_node = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &sound_node), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound_state ignored;
    assert_int_equal(sulfur_audio_node_get_state(sound_node, &ignored), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_start(sound_node, 0U), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_node *extra = NULL;
    assert_int_equal(sulfur_audio_graph_create_constant(graph, &extra), SULFUR_STATUS_RESOURCE_BUSY);

    assert_int_equal(sulfur_audio_node_destroy(output), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_destroy(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_destroy(constant), SULFUR_STATUS_SUCCESS);
    size_t pending = 0U;
    assert_int_equal(sulfur_audio_graph_collect(graph, &pending), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pending, 1U);
    assert_int_equal(sulfur_audio_node_destroy(constant), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_constant(graph, &extra), SULFUR_STATUS_RESOURCE_BUSY);
    render_mono(graph, 512U, samples, 128U);
    assert_int_equal(sulfur_audio_graph_collect(graph, &pending), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pending, 0U);
    assert_int_equal(sulfur_audio_graph_collect(NULL, &pending), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_constant(graph, &extra), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(extra, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(sound_node, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_destroy(sound_node), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(sound_node, 0U, output, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_start(extra, 1000U), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 1000U, samples, 128U);
    for (size_t index = 0U; index < 128U; index++) {
        assert_true(samples[index] == 1.0f);
    }
    assert_int_equal(sulfur_audio_graph_collect(graph, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound_destroy(sound);
    sulfur_audio_graph_destroy(graph);
}

static void test_param_automation(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 1U, 1U);
    sulfur_audio_node *constant = started_constant(graph, 0.0f);
    assert_int_equal(sulfur_audio_node_connect(constant, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_param_information info;
    assert_int_equal(sulfur_audio_node_get_param_information(constant, SULFUR_AUDIO_PARAM_OFFSET, &info),
                     SULFUR_STATUS_SUCCESS);
    assert_true(info.default_value == 1.0f);
    assert_true(info.audio_rate);
    assert_int_equal(sulfur_audio_node_set_param_at(constant, SULFUR_AUDIO_PARAM_OFFSET, 1.0f, 100U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_ramp_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 3.0f, 300U,
                                                  SULFUR_AUDIO_PARAM_LINEAR),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_ramp_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 12.0f, 500U,
                                                  SULFUR_AUDIO_PARAM_EXPONENTIAL),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_approach_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 2.0f, 600U, 50.0),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param_at(constant, SULFUR_AUDIO_PARAM_OFFSET, 7.0f, 900U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_cancel_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 800U),
                     SULFUR_STATUS_SUCCESS);

    float samples[1024];
    render_mono(graph, 0U, samples, 300U);
    render_mono(graph, 300U, samples + 300U, 724U);
    for (size_t frame = 0U; frame < 1024U; frame++) {
        double expected = 0.0;
        if (frame >= 100U && frame < 300U) {
            expected = 1.0 + 2.0 * (double)(frame - 100U) / 200.0;
        } else if (frame >= 300U && frame < 500U) {
            expected = 3.0 * pow(4.0, (double)(frame - 300U) / 200.0);
        } else if (frame >= 500U && frame < 600U) {
            expected = 12.0;
        } else if (frame >= 600U) {
            expected = 2.0 + 10.0 * exp(-(double)(frame - 600U) / 50.0);
        }
        assert_float_equal(samples[frame], (float)expected, 1e-3f);
    }
    float value = 0.0f;
    assert_int_equal(sulfur_audio_node_get_param(constant, SULFUR_AUDIO_PARAM_OFFSET, &value), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value, samples[1023], 1e-6f);

    assert_int_equal(sulfur_audio_node_set_param(constant, SULFUR_AUDIO_PARAM_OFFSET, -4.0f), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 1024U, samples, 128U);
    for (size_t index = 0U; index < 128U; index++) {
        assert_true(samples[index] == -4.0f);
    }
    for (uint64_t index = 0U; index < SULFUR_AUDIO_PARAM_EVENT_CAPACITY; index++) {
        assert_int_equal(sulfur_audio_node_set_param_at(constant, SULFUR_AUDIO_PARAM_OFFSET, 1.0f, 5000U + index),
                         SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_audio_node_set_param_at(constant, SULFUR_AUDIO_PARAM_OFFSET, 1.0f, 6000U),
                     SULFUR_STATUS_RESOURCE_BUSY);
    render_mono(graph, 5100U, samples, 128U);
    assert_int_equal(sulfur_audio_node_set_param_at(constant, SULFUR_AUDIO_PARAM_OFFSET, 1.0f, 6000U),
                     SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_audio_node_ramp_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 0.0f, 10U,
                                                  SULFUR_AUDIO_PARAM_EXPONENTIAL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_ramp_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 1.0f, 10U,
                                                  (sulfur_audio_param_ramp)9),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_approach_param(constant, SULFUR_AUDIO_PARAM_OFFSET, 1.0f, 10U, -1.0),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_set_param(constant, SULFUR_AUDIO_PARAM_OFFSET, NAN),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_set_param(constant, (sulfur_audio_param)99, 1.0f), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_get_param(constant, (sulfur_audio_param)99, &value), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_get_param_information(constant, (sulfur_audio_param)99, &info),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_cancel_param(NULL, SULFUR_AUDIO_PARAM_OFFSET, 0U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
}

static void test_param_connections(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 3U, 3U);
    sulfur_audio_node *modulator = started_constant(graph, 0.5f);
    sulfur_audio_node *carrier = started_constant(graph, 1.0f);
    assert_int_equal(sulfur_audio_node_connect_param(modulator, 0U, carrier, SULFUR_AUDIO_PARAM_OFFSET),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(carrier, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect_param(carrier, 0U, modulator, SULFUR_AUDIO_PARAM_OFFSET),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_connect_param(carrier, 0U, output_of(graph), SULFUR_AUDIO_PARAM_OFFSET),
                     SULFUR_STATUS_UNSUPPORTED);
    float samples[128];
    render_mono(graph, 0U, samples, 128U);
    for (size_t index = 0U; index < 128U; index++) {
        assert_true(samples[index] == 1.5f);
    }
    float value = 0.0f;
    sulfur_audio_node_get_param(carrier, SULFUR_AUDIO_PARAM_OFFSET, &value);
    assert_true(value == 1.5f);
    assert_int_equal(sulfur_audio_node_disconnect_param(modulator, 0U, carrier, SULFUR_AUDIO_PARAM_OFFSET),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_disconnect_param(modulator, 0U, carrier, SULFUR_AUDIO_PARAM_OFFSET),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_disconnect_param(modulator, 0U, output_of(graph), SULFUR_AUDIO_PARAM_OFFSET),
                     SULFUR_STATUS_UNSUPPORTED);
    render_mono(graph, 128U, samples, 128U);
    for (size_t index = 0U; index < 128U; index++) {
        assert_true(samples[index] == 1.0f);
    }
    sulfur_audio_graph_destroy(graph);
}


static void render_stereo(sulfur_audio_graph *graph, uint64_t frame, float *samples, size_t frames)
{
    sulfur_audio_buffer_view view = {.format = stereo_format(), .planes = {samples}, .frames = frames};
    assert_int_equal(sulfur_audio_graph_render(graph, frame, &view), SULFUR_STATUS_SUCCESS);
}

static sulfur_audio_node *surround_merger(sulfur_audio_graph *graph)
{
    sulfur_audio_node *merger = NULL;
    assert_int_equal(sulfur_audio_graph_create_merger(graph, 6U, &merger), SULFUR_STATUS_SUCCESS);
    for (uint32_t channel = 0U; channel < 6U; channel++) {
        sulfur_audio_node *constant = started_constant(graph, (float)(channel + 1U));
        assert_int_equal(sulfur_audio_node_connect(constant, 0U, merger, channel), SULFUR_STATUS_SUCCESS);
    }
    return merger;
}

static void test_channel_mixing(void **state)
{
    (void)state;
    sulfur_audio_graph_description desc = {
        .format = stereo_format(),
        .channel_capacity = 8U,
        .node_capacity = 12U,
        .connection_capacity = 16U,
    };
    sulfur_audio_graph *graph = NULL;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *output = output_of(graph);
    sulfur_audio_node *merger = surround_merger(graph);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(merger, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_CHANNEL_MERGER);
    assert_int_equal(info.input_count, 6U);
    assert_int_equal(sulfur_audio_node_connect(merger, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    float samples[2 * 128];
    render_stereo(graph, 0U, samples, 128U);
    const float half_power = 0.70710678f;
    assert_float_equal(samples[0], 1.0f + half_power * (3.0f + 5.0f), 1e-5f);
    assert_float_equal(samples[1], 2.0f + half_power * (3.0f + 6.0f), 1e-5f);

    sulfur_audio_channel_configuration config;
    assert_int_equal(sulfur_audio_node_get_channel_configuration(output, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(config.channel_count, 2U);
    assert_int_equal(config.mode, SULFUR_AUDIO_CHANNELS_EXPLICIT);
    config.interpretation = SULFUR_AUDIO_INTERPRETATION_DISCRETE;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(output, &config), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 128U, samples, 128U);
    assert_true(samples[0] == 1.0f);
    assert_true(samples[1] == 2.0f);
    config.channel_count = 3U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(output, &config), SULFUR_STATUS_UNSUPPORTED);
    config.channel_count = 2U;
    config.mode = SULFUR_AUDIO_CHANNELS_MAX;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(output, &config), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_disconnect(merger, 0U, output, 0U), SULFUR_STATUS_SUCCESS);

    sulfur_audio_node *splitter = NULL;
    assert_int_equal(sulfur_audio_graph_create_splitter(graph, 6U, &splitter), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_get_information(splitter, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_CHANNEL_SPLITTER);
    assert_int_equal(info.output_count, 6U);
    assert_int_equal(sulfur_audio_node_get_channel_configuration(splitter, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(config.interpretation, SULFUR_AUDIO_INTERPRETATION_DISCRETE);
    config.channel_count = 2U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(splitter, &config), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_connect(merger, 0U, splitter, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(splitter, 3U, output, 0U), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 256U, samples, 128U);
    assert_true(samples[0] == 4.0f);
    assert_true(samples[1] == 0.0f);
    config = (sulfur_audio_channel_configuration){2U, SULFUR_AUDIO_CHANNELS_EXPLICIT, SULFUR_AUDIO_INTERPRETATION_SPEAKERS};
    assert_int_equal(sulfur_audio_node_set_channel_configuration(output, &config), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 384U, samples, 128U);
    assert_true(samples[0] == 4.0f);
    assert_true(samples[1] == 4.0f);
    assert_int_equal(sulfur_audio_node_disconnect(splitter, 3U, output, 0U), SULFUR_STATUS_SUCCESS);

    sulfur_audio_node *selector = NULL;
    assert_int_equal(sulfur_audio_graph_create_selector(graph, 2U, &selector), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_get_information(selector, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_CHANNEL_SELECTOR);
    assert_int_equal(sulfur_audio_node_connect(merger, 0U, selector, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(selector, 0U, output, 0U), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 512U, samples, 128U);
    assert_true(samples[0] == 3.0f);
    assert_int_equal(sulfur_audio_node_select_channel(selector, 5U), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 640U, samples, 128U);
    assert_true(samples[0] == 6.0f);
    assert_int_equal(sulfur_audio_node_select_channel(selector, 7U), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 768U, samples, 128U);
    assert_true(samples[0] == 0.0f);
    assert_int_equal(sulfur_audio_node_select_channel(selector, 0U), SULFUR_STATUS_SUCCESS);
    config = (sulfur_audio_channel_configuration){2U, SULFUR_AUDIO_CHANNELS_CLAMPED_MAX, SULFUR_AUDIO_INTERPRETATION_SPEAKERS};
    assert_int_equal(sulfur_audio_node_set_channel_configuration(selector, &config), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 896U, samples, 128U);
    assert_float_equal(samples[0], 1.0f + half_power * (3.0f + 5.0f), 1e-5f);
    config.mode = SULFUR_AUDIO_CHANNELS_EXPLICIT;
    config.channel_count = 1U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(selector, &config), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 1024U, samples, 128U);
    assert_float_equal(samples[0], half_power * 3.0f + 3.0f + 0.5f * 11.0f, 1e-5f);

    assert_int_equal(sulfur_audio_node_select_channel(selector, 8U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_select_channel(merger, 0U), SULFUR_STATUS_UNSUPPORTED);
    config.channel_count = 0U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(selector, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    config.channel_count = 9U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(selector, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    config.channel_count = 1U;
    config.mode = (sulfur_audio_channel_count_mode)0;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(selector, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    config.mode = SULFUR_AUDIO_CHANNELS_MAX;
    config.interpretation = (sulfur_audio_channel_interpretation)0;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(selector, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_get_channel_configuration(NULL, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_node *invalid = NULL;
    assert_int_equal(sulfur_audio_graph_create_splitter(graph, 0U, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_merger(graph, 9U, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_selector(graph, 8U, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_selector(NULL, 0U, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
}

static void test_speaker_up_mixing(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(stereo_format(), 2U, 2U);
    sulfur_audio_node *constant = started_constant(graph, 0.25f);
    assert_int_equal(sulfur_audio_node_connect(constant, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    float samples[2 * 64];
    render_stereo(graph, 0U, samples, 64U);
    for (size_t index = 0U; index < 128U; index++) {
        assert_true(samples[index] == 0.25f);
    }
    sulfur_audio_graph_destroy(graph);

    graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_format format = stereo_format();
    float stereo[4] = {1.0f, 3.0f, 1.0f, 3.0f};
    sulfur_audio_buffer_view view = {.format = format, .planes = {stereo}, .frames = 2U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_set_looping(sound, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *node = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &node), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(node, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    float mono[64];
    render_mono(graph, 0U, mono, 64U);
    for (size_t index = 0U; index < 64U; index++) {
        assert_true(mono[index] == 2.0f);
    }
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}


static sulfur_audio_sound *impulse_sound(void)
{
    float one = 1.0f;
    sulfur_audio_buffer_view view = {.format = mono_format(), .planes = {&one}, .frames = 1U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static void test_gain(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_node *constant = started_constant(graph, 2.0f);
    sulfur_audio_node *gain = NULL;
    assert_int_equal(sulfur_audio_graph_create_gain(graph, &gain), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(gain, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_GAIN);
    assert_int_equal(sulfur_audio_node_connect(constant, 0U, gain, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param_at(gain, SULFUR_AUDIO_PARAM_GAIN, 0.0f, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_ramp_param(gain, SULFUR_AUDIO_PARAM_GAIN, 1.0f, 256U, SULFUR_AUDIO_PARAM_LINEAR),
                     SULFUR_STATUS_SUCCESS);
    float samples[300];
    render_mono(graph, 0U, samples, 300U);
    for (size_t frame = 0U; frame < 300U; frame++) {
        float expected = frame < 256U ? 2.0f * (float)frame / 256.0f : 2.0f;
        assert_float_equal(samples[frame], expected, 1e-5f);
    }
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, gain, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_gain(NULL, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
}

static void test_waveshaper(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(),2,2);
    sulfur_audio_node *constant, *shaper;
    assert_int_equal(sulfur_audio_graph_create_constant(graph,&constant),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(constant,SULFUR_AUDIO_PARAM_OFFSET,0.5f),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_start(constant,0),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_waveshaper(graph,&shaper),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(constant,0,shaper,0),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(shaper,0,output_of(graph),0),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_waveshaper_curve(shaper,(const float[]){1,0,-1},3),SULFUR_STATUS_SUCCESS);
    float samples[512];
    render_mono(graph,0,samples,512);
    assert_float_equal(samples[0],-0.5f,1e-6);
    for (uint32_t factor = 2; factor <= 4; factor *= 2) {
        assert_int_equal(sulfur_audio_node_set_waveshaper_oversample(shaper,factor),SULFUR_STATUS_SUCCESS);
        render_mono(graph,(uint64_t)(factor/2)*512,samples,512);
        assert_float_equal(samples[0],0.f,1e-6);
        assert_float_equal(samples[511],-0.5f,1e-5);
    }
    assert_int_equal(sulfur_audio_node_set_bypass(shaper,true),SULFUR_STATUS_SUCCESS);
    render_mono(graph,1536,samples,512);
    assert_float_equal(samples[0],0.5f,1e-6);
    sulfur_audio_graph_destroy(graph);
}

static void test_delay(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_sound *sound = ramp_sound(1000U, 1.0f);
    sulfur_audio_node *source = NULL;
    sulfur_audio_node *delay = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_delay(graph, 0.01, &delay), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(delay, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_DELAY);
    sulfur_audio_param_information param;
    assert_int_equal(sulfur_audio_node_get_param_information(delay, SULFUR_AUDIO_PARAM_DELAY_TIME, &param),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(param.maximum, 0.01f, 1e-7f);
    assert_int_equal(sulfur_audio_node_connect(source, 0U, delay, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(delay, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(delay, SULFUR_AUDIO_PARAM_DELAY_TIME, 100.5f / RATE),
                     SULFUR_STATUS_SUCCESS);
    float samples[900];
    render_mono(graph, 0U, samples, 900U);
    for (size_t frame = 0U; frame < 900U; frame++) {
        float expected = 0.0f;
        if (frame == 100U) {
            expected = 0.5f * ramp_value(0U);
        } else if (frame > 100U) {
            expected = 0.5f * (ramp_value(frame - 101U) + ramp_value(frame - 100U));
        }
        assert_float_equal(samples[frame], expected, 1e-5f);
    }
    assert_int_equal(sulfur_audio_node_set_param(delay, SULFUR_AUDIO_PARAM_DELAY_TIME, 1.0f), SULFUR_STATUS_SUCCESS);
    float clamped = 0.0f;
    render_mono(graph, 900U, samples, 228U);
    assert_int_equal(sulfur_audio_node_get_param(delay, SULFUR_AUDIO_PARAM_DELAY_TIME, &clamped),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(clamped, 0.01f, 1e-7f);
    assert_int_equal(sulfur_audio_graph_create_delay(graph, 0.0, &delay), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_delay(graph, 181.0, &delay), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}

static void test_feedback_delay(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 4U, 6U);
    sulfur_audio_sound *sound = impulse_sound();
    sulfur_audio_node *source = NULL;
    sulfur_audio_node *gain = NULL;
    sulfur_audio_node *delay = NULL;
    sulfur_audio_node *other = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_gain(graph, &gain), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_delay(graph, 1.0, &delay), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_gain(graph, &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(gain, SULFUR_AUDIO_PARAM_GAIN, 0.5f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(delay, SULFUR_AUDIO_PARAM_DELAY_TIME, 375.0f / RATE),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(source, 0U, gain, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, delay, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(delay, 0U, gain, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, other, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(other, 0U, gain, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    float samples[2000];
    render_mono(graph, 0U, samples, 2000U);
    for (size_t frame = 0U; frame < 2000U; frame++) {
        float expected = 0.0f;
        if (frame % 375U == 0U) {
            expected = powf(0.5f, (float)(frame / 375U) + 1.0f);
        }
        assert_float_equal(samples[frame], expected, 1e-6f);
    }
    sulfur_audio_graph_destroy(graph);

    sulfur_audio_sound_destroy(sound);
    sound = impulse_sound();
    graph = create_graph(mono_format(), 3U, 4U);
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_gain(graph, &gain), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_delay(graph, 1.0, &delay), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(gain, SULFUR_AUDIO_PARAM_GAIN, 0.5f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(delay, SULFUR_AUDIO_PARAM_DELAY_TIME, 10.0f / RATE),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(source, 0U, gain, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, delay, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(delay, 0U, gain, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(gain, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 0U, samples, 300U);
    for (size_t frame = 0U; frame < 300U; frame++) {
        float expected = frame % 128U == 0U ? powf(0.5f, (float)(frame / 128U) + 1.0f) : 0.0f;
        assert_float_equal(samples[frame], expected, 1e-6f);
    }
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}


static const double test_two_pi = 2.0 * 3.14159265358979323846264338327950288;

static sulfur_audio_node *oscillator_to_output(sulfur_audio_graph *graph, sulfur_audio_oscillator_type type,
                                              float frequency)
{
    sulfur_audio_node *oscillator = NULL;
    assert_int_equal(sulfur_audio_graph_create_oscillator(graph, type, &oscillator), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(oscillator, SULFUR_AUDIO_PARAM_FREQUENCY, frequency),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(oscillator, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_start(oscillator, 0U), SULFUR_STATUS_SUCCESS);
    return oscillator;
}

static void test_sine_oscillator(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_node *oscillator = oscillator_to_output(graph, SULFUR_AUDIO_OSCILLATOR_SINE, 1000.0f);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(oscillator, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_OSCILLATOR);
    sulfur_audio_param_information param;
    assert_int_equal(sulfur_audio_node_get_param_information(oscillator, SULFUR_AUDIO_PARAM_FREQUENCY, &param),
                     SULFUR_STATUS_SUCCESS);
    assert_true(param.default_value == 440.0f);
    assert_true(param.maximum == 24000.0f);
    assert_int_equal(sulfur_audio_node_stop(oscillator, 384U), SULFUR_STATUS_SUCCESS);
    float samples[512];
    render_mono(graph, 0U, samples, 256U);
    for (size_t frame = 0U; frame < 256U; frame++) {
        assert_float_equal(samples[frame], (float)sin(test_two_pi * 1000.0 * (double)frame / RATE), 1e-5f);
    }
    assert_int_equal(sulfur_audio_node_set_param(oscillator, SULFUR_AUDIO_PARAM_DETUNE, 1200.0f),
                     SULFUR_STATUS_SUCCESS);
    render_mono(graph, 256U, samples + 256U, 256U);
    for (size_t frame = 256U; frame < 384U; frame++) {
        double phase = 1000.0 * 256.0 / RATE + 2000.0 * (double)(frame - 256U) / RATE;
        assert_float_equal(samples[frame], (float)sin(test_two_pi * phase), 1e-4f);
    }
    for (size_t frame = 384U; frame < 512U; frame++) {
        assert_true(samples[frame] == 0.0f);
    }
    assert_int_equal(node_state(oscillator), SULFUR_AUDIO_SOUND_STOPPED);
    sulfur_audio_graph_destroy(graph);
}

static void test_builtin_waveforms(void **state)
{
    (void)state;
    const sulfur_audio_oscillator_type types[] = {SULFUR_AUDIO_OSCILLATOR_SQUARE, SULFUR_AUDIO_OSCILLATOR_SAWTOOTH,
                                                  SULFUR_AUDIO_OSCILLATOR_TRIANGLE};
    const float quarter[] = {0.8f, 0.4f, 0.98f};
    for (size_t type = 0U; type < 3U; type++) {
        sulfur_audio_graph *graph = create_graph(mono_format(), 1U, 1U);
        oscillator_to_output(graph, types[type], 100.0f);
        float samples[480];
        render_mono(graph, 0U, samples, 480U);
        float peak = 0.0f;
        double sum = 0.0;
        for (size_t frame = 0U; frame < 480U; frame++) {
            peak = fabsf(samples[frame]) > peak ? fabsf(samples[frame]) : peak;
            sum += samples[frame];
        }
        assert_true(peak <= 1.0001f);
        assert_true(peak > 0.85f);
        assert_true(fabs(sum / 480.0) < 1e-3);
        assert_true(samples[120] > quarter[type]);
        assert_true(samples[360] < -quarter[type]);
        sulfur_audio_graph_destroy(graph);
    }

    sulfur_audio_graph *graph = create_graph(mono_format(), 1U, 1U);
    oscillator_to_output(graph, SULFUR_AUDIO_OSCILLATOR_SQUARE, 15000.0f);
    float samples[256];
    render_mono(graph, 0U, samples, 256U);
    double ratio = 0.0;
    for (size_t frame = 1U; frame < 256U; frame++) {
        double sine = sin(test_two_pi * 15000.0 * (double)frame / RATE);
        if (fabs(sine) > 0.5) {
            if (ratio == 0.0) {
                ratio = samples[frame] / sine;
            }
            assert_float_equal(samples[frame] / sine, ratio, 2e-2);
        }
    }
    assert_true(ratio > 1.0);
    sulfur_audio_graph_destroy(graph);
}

static void test_periodic_wave(void **state)
{
    (void)state;
    float real[3] = {5.0f, 0.0f, 0.0f};
    float imaginary[3] = {0.0f, 0.5f, 0.0f};
    sulfur_audio_periodic_wave *quiet = NULL;
    sulfur_audio_periodic_wave *loud = NULL;
    assert_int_equal(sulfur_audio_periodic_wave_create(real, imaginary, 3U, false, &quiet), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_periodic_wave_create(NULL, imaginary, 3U, true, &loud), SULFUR_STATUS_SUCCESS);
    sulfur_audio_graph *graph = create_graph(mono_format(), 1U, 1U);
    sulfur_audio_node *oscillator = oscillator_to_output(graph, SULFUR_AUDIO_OSCILLATOR_SINE, 375.0f);
    assert_int_equal(sulfur_audio_node_set_periodic_wave(oscillator, quiet), SULFUR_STATUS_SUCCESS);
    sulfur_audio_periodic_wave_destroy(quiet);
    float samples[128];
    render_mono(graph, 0U, samples, 128U);
    for (size_t frame = 0U; frame < 128U; frame++) {
        assert_float_equal(samples[frame], 0.5f * (float)sin(test_two_pi * 375.0 * (double)frame / RATE), 1e-4f);
    }
    assert_int_equal(sulfur_audio_node_set_periodic_wave(oscillator, loud), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 128U, samples, 128U);
    for (size_t frame = 0U; frame < 128U; frame++) {
        assert_float_equal(samples[frame], (float)sin(test_two_pi * 375.0 * (double)(frame + 128U) / RATE), 1e-4f);
    }
    assert_int_equal(sulfur_audio_node_set_oscillator(oscillator, SULFUR_AUDIO_OSCILLATOR_SINE), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_oscillator(oscillator, SULFUR_AUDIO_OSCILLATOR_TRIANGLE),
                     SULFUR_STATUS_SUCCESS);
    render_mono(graph, 256U, samples, 128U);
    size_t pending = 1U;
    assert_int_equal(sulfur_audio_graph_collect(graph, &pending), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pending, 0U);

    assert_int_equal(sulfur_audio_node_set_oscillator(oscillator, SULFUR_AUDIO_OSCILLATOR_CUSTOM),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_set_periodic_wave(oscillator, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_set_oscillator(output_of(graph), SULFUR_AUDIO_OSCILLATOR_SINE),
                     SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_node *invalid = NULL;
    assert_int_equal(sulfur_audio_graph_create_oscillator(graph, SULFUR_AUDIO_OSCILLATOR_CUSTOM, &invalid),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_periodic_wave *wave = NULL;
    assert_int_equal(sulfur_audio_periodic_wave_create(real, imaginary, 1U, false, &wave),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_periodic_wave_create(NULL, NULL, 3U, false, &wave), SULFUR_STATUS_INVALID_ARGUMENT);
    imaginary[2] = INFINITY;
    assert_int_equal(sulfur_audio_periodic_wave_create(NULL, imaginary, 3U, false, &wave),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_periodic_wave_retain(NULL, &wave), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_periodic_wave_destroy(NULL);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_periodic_wave_destroy(loud);
}


static float filtered_peak(sulfur_audio_graph *graph, sulfur_audio_node *oscillator, float frequency)
{
    assert_int_equal(sulfur_audio_node_set_param(oscillator, SULFUR_AUDIO_PARAM_FREQUENCY, frequency),
                     SULFUR_STATUS_SUCCESS);
    static float samples[4800];
    static uint64_t frame;
    render_mono(graph, frame, samples, 4800U);
    frame += 4800U;
    float peak = 0.0f;
    for (size_t index = 3840U; index < 4800U; index++) {
        peak = fabsf(samples[index]) > peak ? fabsf(samples[index]) : peak;
    }
    return peak;
}

static void test_biquad_filters(void **state)
{
    (void)state;
    const sulfur_audio_biquad_type types[] = {
        SULFUR_AUDIO_BIQUAD_LOWPASS,  SULFUR_AUDIO_BIQUAD_HIGHPASS,  SULFUR_AUDIO_BIQUAD_BANDPASS,
        SULFUR_AUDIO_BIQUAD_LOWSHELF, SULFUR_AUDIO_BIQUAD_HIGHSHELF, SULFUR_AUDIO_BIQUAD_PEAKING,
        SULFUR_AUDIO_BIQUAD_NOTCH,    SULFUR_AUDIO_BIQUAD_ALLPASS,
    };
    const float frequencies[] = {100.0f, 1000.0f, 10000.0f};
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_node *oscillator = NULL;
    sulfur_audio_node *filter = NULL;
    assert_int_equal(sulfur_audio_graph_create_oscillator(graph, SULFUR_AUDIO_OSCILLATOR_SINE, &oscillator),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_biquad(graph, SULFUR_AUDIO_BIQUAD_LOWPASS, &filter),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(filter, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_BIQUAD);
    assert_int_equal(sulfur_audio_node_connect(oscillator, 0U, filter, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(filter, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_start(oscillator, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(filter, SULFUR_AUDIO_PARAM_FREQUENCY, 1000.0f),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(filter, SULFUR_AUDIO_PARAM_GAIN, 6.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(filter, SULFUR_AUDIO_PARAM_Q, 2.0f), SULFUR_STATUS_SUCCESS);
    float silence[128];
    render_mono(graph, 0U, silence, 128U);
    filtered_peak(graph, oscillator, 100.0f);
    for (size_t type = 0U; type < sizeof(types) / sizeof(types[0]); type++) {
        assert_int_equal(sulfur_audio_node_set_biquad(filter, types[type]), SULFUR_STATUS_SUCCESS);
        float magnitudes[3];
        float phases[3];
        assert_int_equal(sulfur_audio_node_biquad_response(filter, frequencies, 3U, magnitudes, phases),
                         SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < 3U; index++) {
            float peak = filtered_peak(graph, oscillator, frequencies[index]);
            assert_float_equal(peak, magnitudes[index], 0.02f * magnitudes[index] + 1e-3f);
        }
        if (types[type] == SULFUR_AUDIO_BIQUAD_LOWPASS) {
            assert_true(magnitudes[0] > 0.99f && magnitudes[2] < 0.02f);
        } else if (types[type] == SULFUR_AUDIO_BIQUAD_HIGHPASS) {
            assert_true(magnitudes[0] < 0.02f && magnitudes[2] > 0.99f);
        } else if (types[type] == SULFUR_AUDIO_BIQUAD_PEAKING) {
            assert_float_equal(magnitudes[1], powf(10.0f, 6.0f / 20.0f), 1e-3f);
        } else if (types[type] == SULFUR_AUDIO_BIQUAD_NOTCH) {
            assert_true(magnitudes[1] < 1e-3f);
        } else if (types[type] == SULFUR_AUDIO_BIQUAD_ALLPASS) {
            for (size_t index = 0U; index < 3U; index++) {
                assert_float_equal(magnitudes[index], 1.0f, 1e-4f);
            }
        }
    }
    float outside[] = {-1.0f, 30000.0f};
    float magnitudes[2];
    float phases[2];
    assert_int_equal(sulfur_audio_node_biquad_response(filter, outside, 2U, magnitudes, phases), SULFUR_STATUS_SUCCESS);
    assert_true(isnan(magnitudes[0]) && isnan(phases[1]));
    assert_int_equal(sulfur_audio_node_ramp_param(filter, SULFUR_AUDIO_PARAM_FREQUENCY, 5000.0f, 30000U,
                                                  SULFUR_AUDIO_PARAM_EXPONENTIAL),
                     SULFUR_STATUS_SUCCESS);
    float peak = filtered_peak(graph, oscillator, 3000.0f);
    assert_true(isfinite(peak));
    assert_int_equal(sulfur_audio_node_biquad_response(output_of(graph), outside, 2U, magnitudes, phases),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_set_biquad(output_of(graph), SULFUR_AUDIO_BIQUAD_LOWPASS),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_set_biquad(filter, (sulfur_audio_biquad_type)0),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_node *invalid = NULL;
    assert_int_equal(sulfur_audio_graph_create_biquad(graph, (sulfur_audio_biquad_type)9, &invalid),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
}


static void test_compressor(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_node *level = started_constant(graph, 1.0f);
    sulfur_audio_node *compressor = NULL;
    assert_int_equal(sulfur_audio_graph_create_compressor(graph, &compressor), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(compressor, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_COMPRESSOR);
    sulfur_audio_param_information param;
    assert_int_equal(sulfur_audio_node_get_param_information(compressor, SULFUR_AUDIO_PARAM_RATIO, &param),
                     SULFUR_STATUS_SUCCESS);
    assert_true(param.default_value == 12.0f && !param.audio_rate);
    assert_int_equal(sulfur_audio_node_connect(level, 0U, compressor, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(compressor, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);

    static float samples[9600];
    render_mono(graph, 0U, samples, 9600U);
    for (size_t frame = 0U; frame < 288U; frame++) {
        assert_true(samples[frame] == 0.0f);
    }
    double curve = (1.0 / 12.0 - 1.0) * 24.0 * 24.0 / 60.0;
    double makeup = -0.6 * curve;
    assert_float_equal(samples[9599], (float)pow(10.0, (curve + makeup) / 20.0), 1e-3f);
    float reduction = 0.0f;
    assert_int_equal(sulfur_audio_node_compressor_reduction(compressor, &reduction), SULFUR_STATUS_SUCCESS);
    assert_float_equal(reduction, (float)curve, 1e-3f);

    assert_int_equal(sulfur_audio_node_set_param(level, SULFUR_AUDIO_PARAM_OFFSET, 0.001f), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 9600U, samples, 9600U);
    assert_float_equal(reduction, (float)curve, 1e-3f);
    sulfur_audio_node_compressor_reduction(compressor, &reduction);
    assert_float_equal(reduction, (float)(curve * exp(-9600.0 / (0.25 * RATE))), 0.05f);
    render_mono(graph, 19200U, samples, 9600U);
    render_mono(graph, 28800U, samples, 9600U);
    double released = curve * exp(-28799.0 / (0.25 * RATE));
    assert_float_equal(samples[9599], (float)(0.001 * pow(10.0, (released + makeup) / 20.0)), 1e-5f);

    assert_int_equal(sulfur_audio_node_set_param(level, SULFUR_AUDIO_PARAM_OFFSET, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(compressor, SULFUR_AUDIO_PARAM_KNEE, 0.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(compressor, SULFUR_AUDIO_PARAM_RATIO, 4.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(compressor, SULFUR_AUDIO_PARAM_THRESHOLD, -20.0f),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(compressor, SULFUR_AUDIO_PARAM_ATTACK, 0.0f), SULFUR_STATUS_SUCCESS);
    render_mono(graph, 38400U, samples, 1024U);
    sulfur_audio_node_compressor_reduction(compressor, &reduction);
    assert_float_equal(reduction, -15.0f, 1e-3f);
    assert_float_equal(samples[1023], (float)pow(10.0, (-15.0 + 9.0) / 20.0), 1e-4f);

    assert_int_equal(sulfur_audio_node_compressor_reduction(output_of(graph), &reduction), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_compressor_reduction(NULL, &reduction), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_compressor(NULL, &compressor), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
}

static sulfur_audio_resource *response_resource(const float *samples, uint32_t channels, size_t frames,
                                                uint32_t sample_rate)
{
    sulfur_audio_buffer_view view = {
        .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                   .layout = SULFUR_AUDIO_PLANAR,
                   .sample_rate = sample_rate,
                   .channel_count = channels},
        .frames = frames,
    };
    for (uint32_t channel = 0U; channel < channels; channel++) {
        view.planes[channel] = (void *)(samples + (size_t)channel * frames);
    }
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    return resource;
}

static float response_value(size_t frame)
{
    return (float)sin(0.37 * (double)frame) * expf(-(float)frame / 300.0f);
}

static void test_convolution_matches_direct_sum(void **state)
{
    (void)state;
    enum { RESPONSE = 700, SIGNAL = 1000, FRAMES = 2048 };
    static float response[RESPONSE];
    for (size_t frame = 0U; frame < RESPONSE; frame++) {
        response[frame] = response_value(frame);
    }
    sulfur_audio_resource *resource = response_resource(response, 1U, RESPONSE, RATE);
    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    bool scheduled = false;
    static const uint32_t blocks[] = {0U, 100U};
    for (size_t block = 0U; block < sizeof(blocks) / sizeof(blocks[0]); block++) {
        sulfur_audio_graph_description desc = {
            .format = mono_format(), .block_frames = blocks[block], .node_capacity = 2U, .connection_capacity = 2U};
        sulfur_audio_graph *graph = NULL;
        assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_SUCCESS);
        sulfur_audio_sound *sound = ramp_sound(SIGNAL, 1.0f);
        sulfur_audio_node *source = NULL;
        sulfur_audio_node *convolver = NULL;
        assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &source), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_graph_create_convolver(graph, &convolver), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, false), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_node_connect(source, 0U, convolver, 0U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_node_connect(convolver, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
        static float samples[FRAMES];
        render_mono(graph, 0U, samples, 777U);
        for (size_t done = 777U; done < FRAMES;) {
            sulfur_audio_buffer_view tail = {.format = mono_format(), .planes = {samples + done},
                                              .frames = FRAMES - done < 64U ? FRAMES - done : 64U};
            assert_int_equal(sulfur_audio_graph_render_accelerated(graph, sulfur_math_context_executor(math),
                                                                   done, &tail), SULFUR_STATUS_SUCCESS);
            if (!scheduled) {
                sulfur_math_diagnostics diagnostics;
                assert_int_equal(sulfur_math_last_diagnostics(math, &diagnostics), SULFUR_STATUS_SUCCESS);
                scheduled = diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED;
                if (scheduled && getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
                    printf("Convolver forward FFT batch: %.3f ms on Vulkan\n",
                           diagnostics.compute_device_seconds * 1000.0);
                }
            }
            done += tail.frames;
        }
        for (size_t frame = 0U; frame < FRAMES; frame++) {
            double expected = 0.0;
            for (size_t tap = 0U; tap < RESPONSE && tap <= frame; tap++) {
                if (frame - tap < SIGNAL) {
                    expected += (double)response[tap] * ramp_value(frame - tap);
                }
            }
            assert_float_equal(samples[frame], (float)expected, 2e-4f);
        }
        sulfur_audio_graph_destroy(graph);
        sulfur_audio_sound_destroy(sound);
    }
    if (getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
        assert_true(scheduled);
    }
    sulfur_math_context_destroy(math);
    sulfur_audio_resource_destroy(resource);
}

static void test_convolution_channels(void **state)
{
    (void)state;
    sulfur_audio_graph_description desc = {
        .format = stereo_format(), .channel_capacity = 4U, .node_capacity = 8U, .connection_capacity = 8U};
    sulfur_audio_graph *graph = NULL;
    assert_int_equal(sulfur_audio_graph_create(&desc, &graph), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *convolver = NULL;
    assert_int_equal(sulfur_audio_graph_create_convolver(graph, &convolver), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(convolver, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_CONVOLVER);
    sulfur_audio_channel_configuration config;
    assert_int_equal(sulfur_audio_node_get_channel_configuration(convolver, &config), SULFUR_STATUS_SUCCESS);
    assert_true(config.channel_count == 2U && config.mode == SULFUR_AUDIO_CHANNELS_CLAMPED_MAX);
    config.channel_count = 3U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(convolver, &config), SULFUR_STATUS_UNSUPPORTED);
    config.channel_count = 1U;
    config.mode = SULFUR_AUDIO_CHANNELS_MAX;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(convolver, &config), SULFUR_STATUS_UNSUPPORTED);
    config.mode = SULFUR_AUDIO_CHANNELS_EXPLICIT;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(convolver, &config), SULFUR_STATUS_SUCCESS);
    config.channel_count = 2U;
    config.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(convolver, &config), SULFUR_STATUS_SUCCESS);

    sulfur_audio_node *merger = NULL;
    assert_int_equal(sulfur_audio_graph_create_merger(graph, 2U, &merger), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *left = started_constant(graph, 1.0f);
    sulfur_audio_node *right = started_constant(graph, 10.0f);
    assert_int_equal(sulfur_audio_node_connect(left, 0U, merger, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(right, 0U, merger, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(merger, 0U, convolver, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(convolver, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);

    static float samples[2U * 512U];
    render_stereo(graph, 0U, samples, 256U);
    for (size_t index = 0U; index < 512U; index++) {
        assert_true(samples[index] == 0.0f);
    }

    static const float true_stereo[4][2] = {{1.0f, 0.5f}, {2.0f, 0.0f}, {0.0f, 3.0f}, {0.25f, 0.25f}};
    float planar[8];
    for (uint32_t channel = 0U; channel < 4U; channel++) {
        planar[channel * 2U] = true_stereo[channel][0];
        planar[channel * 2U + 1U] = true_stereo[channel][1];
    }
    sulfur_audio_resource *resource = response_resource(planar, 4U, 2U, RATE);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, false), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    render_stereo(graph, 256U, samples, 512U);
    assert_float_equal(samples[0], 1.0f, 1e-4f);
    assert_float_equal(samples[1], 2.0f + 10.0f * 0.25f, 1e-4f);
    assert_float_equal(samples[2], 1.5f + 10.0f * 3.0f, 1e-4f);
    assert_float_equal(samples[3], 2.0f + 10.0f * 0.5f, 1e-4f);
    assert_float_equal(samples[1022], 31.5f, 1e-4f);
    assert_float_equal(samples[1023], 7.0f, 1e-4f);

    resource = response_resource(planar, 2U, 4U, RATE);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, false), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    config.channel_count = 1U;
    assert_int_equal(sulfur_audio_node_set_channel_configuration(convolver, &config), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 768U, samples, 512U);
    float mono = 0.5f * (1.0f + 10.0f);
    assert_float_equal(samples[1022], mono * (1.0f + 0.5f + 2.0f + 0.0f), 1e-3f);
    assert_float_equal(samples[1023], mono * (0.0f + 3.0f + 0.25f + 0.25f), 1e-3f);

    float spike = 1.0f;
    resource = response_resource(&spike, 1U, 1U, RATE);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, false), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    render_stereo(graph, 1280U, samples, 512U);
    assert_float_equal(samples[1022], mono, 1e-4f);
    assert_float_equal(samples[1023], mono, 1e-4f);

    assert_int_equal(sulfur_audio_node_set_convolver(convolver, NULL, true), SULFUR_STATUS_SUCCESS);
    render_stereo(graph, 1792U, samples, 512U);
    for (size_t index = 0U; index < 1024U; index++) {
        assert_true(samples[index] == 0.0f);
    }
    sulfur_audio_graph_destroy(graph);
}

static void test_convolution_normalize_and_errors(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 3U, 2U);
    sulfur_audio_sound *sound = impulse_sound();
    sulfur_audio_node *source = NULL;
    sulfur_audio_node *convolver = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_convolver(graph, &convolver), SULFUR_STATUS_SUCCESS);
    float response[200];
    for (size_t frame = 0U; frame < 200U; frame++) {
        response[frame] = frame % 2U == 0U ? 0.5f : -0.5f;
    }
    sulfur_audio_resource *resource = response_resource(response, 1U, 200U, RATE);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, true), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_node_connect(source, 0U, convolver, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(convolver, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    float samples[256];
    render_mono(graph, 0U, samples, 256U);
    float scale = (float)(0.00125 / 0.5 * 44100.0 / RATE);
    assert_float_equal(samples[0], 0.5f * scale, 1e-6f);
    assert_float_equal(samples[199], -0.5f * scale, 1e-6f);
    assert_true(fabsf(samples[200]) < 1e-6f);

    float silent[4] = {0.0f};
    resource = response_resource(silent, 4U, 1U, RATE);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, true), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    float three[3] = {1.0f, 1.0f, 1.0f};
    resource = response_resource(three, 3U, 1U, RATE);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, true), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_resource_destroy(resource);
    resource = response_resource(three, 1U, 3U, RATE / 2U);
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, true), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_set_convolver(output_of(graph), resource, true), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_set_convolver(NULL, resource, true), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_graph_create_convolver(NULL, &convolver), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_graph_create_convolver(graph, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}

static void test_analyser_time_domain(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(stereo_format(), 4U, 4U);
    sulfur_audio_node *analyser = NULL;
    assert_int_equal(sulfur_audio_graph_create_analyser(graph, &analyser), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node_information info;
    sulfur_audio_node_get_information(analyser, &info);
    assert_int_equal(info.kind, SULFUR_AUDIO_NODE_ANALYSER);
    sulfur_audio_analyser_configuration config;
    assert_int_equal(sulfur_audio_node_get_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(config.fft_size, 2048U);
    assert_true(config.min_decibels == -100.0f && config.max_decibels == -30.0f && config.smoothing == 0.8f);

    sulfur_audio_analyser_configuration invalid = config;
    invalid.fft_size = 48U;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid.fft_size = 16U;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid.fft_size = 65536U;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = config;
    invalid.max_decibels = invalid.min_decibels;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = config;
    invalid.smoothing = 1.5f;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_set_analyser(output_of(graph), &config), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_node_get_analyser(NULL, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    config.fft_size = 32U;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);

    float recent[40];
    for (size_t index = 0U; index < 40U; index++) {
        recent[index] = -7.0f;
    }
    assert_int_equal(sulfur_audio_node_analyser_time_data(analyser, recent, 40U), SULFUR_STATUS_SUCCESS);
    for (size_t index = 0U; index < 32U; index++) {
        assert_true(recent[index] == 0.0f);
    }
    assert_true(recent[32] == -7.0f);

    sulfur_audio_sound *sound = ramp_sound(4096U, 1.0f);
    sulfur_audio_node *source = NULL;
    sulfur_audio_node *merger = NULL;
    assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_merger(graph, 2U, &merger), SULFUR_STATUS_SUCCESS);
    sulfur_audio_node *right = started_constant(graph, -0.5f);
    assert_int_equal(sulfur_audio_node_connect(source, 0U, merger, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(right, 0U, merger, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(merger, 0U, analyser, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(analyser, 0U, output_of(graph), 0U), SULFUR_STATUS_SUCCESS);
    static float samples[2U * 1024U];
    render_stereo(graph, 0U, samples, 1024U);
    for (size_t frame = 0U; frame < 1024U; frame++) {
        assert_float_equal(samples[2U * frame], ramp_value(frame), 1e-6f);
        assert_true(samples[2U * frame + 1U] == -0.5f);
    }
    assert_int_equal(sulfur_audio_node_analyser_time_data(analyser, recent, 32U), SULFUR_STATUS_SUCCESS);
    uint8_t bytes[32];
    assert_int_equal(sulfur_audio_node_analyser_time_bytes(analyser, bytes, 32U), SULFUR_STATUS_SUCCESS);
    for (size_t index = 0U; index < 32U; index++) {
        float mono = 0.5f * (ramp_value(992U + index) - 0.5f);
        assert_float_equal(recent[index], mono, 1e-6f);
        assert_int_equal(bytes[index], (uint8_t)floor(128.0 * (1.0 + mono)));
    }
    assert_int_equal(sulfur_audio_node_analyser_time_data(analyser, NULL, 32U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_analyser_time_bytes(analyser, bytes, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_analyser_time_data(source, recent, 32U), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_graph_create_analyser(NULL, &analyser), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
}

static void test_analyser_frequency_domain(void **state)
{
    (void)state;
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_node *oscillator = NULL;
    sulfur_audio_node *analyser = NULL;
    assert_int_equal(sulfur_audio_graph_create_oscillator(graph, SULFUR_AUDIO_OSCILLATOR_SINE, &oscillator),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_set_param(oscillator, SULFUR_AUDIO_PARAM_FREQUENCY, 64.0f * RATE / 2048.0f),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_start(oscillator, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_graph_create_analyser(graph, &analyser), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_connect(oscillator, 0U, analyser, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_analyser_configuration config = {
        .fft_size = 2048U, .min_decibels = -100.0f, .max_decibels = -10.0f, .smoothing = 0.0f};
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);
    static float samples[4096];
    render_mono(graph, 0U, samples, 4096U);
    for (size_t frame = 0U; frame < 4096U; frame++) {
        assert_true(samples[frame] == 0.0f);
    }

    static float decibels[1024];
    assert_int_equal(sulfur_audio_node_analyser_frequency_data(analyser, decibels, 1024U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(decibels[64], 20.0f * log10f(0.21f), 0.02f);
    assert_float_equal(decibels[63], 20.0f * log10f(0.125f), 0.02f);
    assert_float_equal(decibels[66], 20.0f * log10f(0.02f), 0.1f);
    assert_true(decibels[10] < -100.0f && decibels[300] < -100.0f);
    uint8_t levels[1024];
    assert_int_equal(sulfur_audio_node_analyser_frequency_bytes(analyser, levels, 1024U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(levels[64], (uint8_t)floor(255.0 / 90.0 * (decibels[64] + 100.0)));
    assert_int_equal(levels[10], 0U);

    config.max_decibels = -20.0f;
    config.smoothing = 0.5f;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_analyser_frequency_bytes(analyser, levels, 1024U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(levels[64], 255U);
    render_mono(graph, 4096U, samples, 128U);
    assert_int_equal(sulfur_audio_node_analyser_frequency_data(analyser, decibels, 1024U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(decibels[64], 20.0f * log10f(0.21f), 0.02f);
    render_mono(graph, 4224U, samples, 128U);
    config.smoothing = 0.0f;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);
    config.smoothing = 0.5f;
    config.fft_size = 1024U;
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_node_analyser_frequency_data(analyser, decibels, 1024U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(decibels[32], 20.0f * log10f(0.105f), 0.02f);
    assert_int_equal(sulfur_audio_node_analyser_frequency_data(analyser, decibels, 512U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(decibels[32], 20.0f * log10f(0.105f), 0.02f);
    render_mono(graph, 4352U, samples, 128U);
    assert_int_equal(sulfur_audio_node_analyser_frequency_data(analyser, decibels, 512U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(decibels[32], 20.0f * log10f(0.1575f), 0.02f);

    assert_int_equal(sulfur_audio_node_analyser_frequency_data(analyser, NULL, 512U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_node_analyser_frequency_bytes(oscillator, levels, 512U), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_graph_destroy(graph);
}

static void test_allocation_failure(void **state)
{
    (void)state;
#ifdef __linux__
    sulfur_audio_graph_description desc = {.format = stereo_format(), .node_capacity = 2U, .connection_capacity = 2U};
    for (unsigned failure = 1U; failure <= 14U; failure++) {
        sulfur_audio_graph *graph = NULL;
        calloc_failure_countdown = failure;
        sulfur_status status = sulfur_audio_graph_create(&desc, &graph);
        calloc_failure_countdown = 0U;
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_audio_graph_destroy(graph);
            continue;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(graph);
    }
    sulfur_audio_graph *graph = create_graph(mono_format(), 2U, 2U);
    sulfur_audio_sound *sound = ramp_sound(64U, 1.0f);
    for (unsigned failure = 1U; failure <= 4U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_sound(graph, sound, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    for (unsigned failure = 1U; failure <= 5U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_constant(graph, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_gain(graph, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    for (unsigned failure = 1U; failure <= 7U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_delay(graph, 0.1, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    for (unsigned failure = 1U; failure <= 7U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_biquad(graph, SULFUR_AUDIO_BIQUAD_NOTCH, &node),
                         SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_compressor(graph, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    for (unsigned failure = 1U; failure <= 8U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_oscillator(graph, SULFUR_AUDIO_OSCILLATOR_SQUARE, &node),
                         SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    for (unsigned failure = 1U; failure <= 4U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_convolver(graph, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    sulfur_audio_node *convolver = NULL;
    assert_int_equal(sulfur_audio_graph_create_convolver(graph, &convolver), SULFUR_STATUS_SUCCESS);
    float response[3] = {1.0f, 0.5f, 0.25f};
    sulfur_audio_resource *resource = response_resource(response, 1U, 3U, RATE);
    for (unsigned failure = 1U; failure <= 7U; failure++) {
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, true), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
    }
    assert_int_equal(sulfur_audio_node_set_convolver(convolver, resource, true), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_node_destroy(convolver), SULFUR_STATUS_SUCCESS);
    for (unsigned failure = 1U; failure <= 10U; failure++) {
        sulfur_audio_node *node = NULL;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_graph_create_analyser(graph, &node), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
        assert_null(node);
    }
    sulfur_audio_node *analyser = NULL;
    assert_int_equal(sulfur_audio_graph_create_analyser(graph, &analyser), SULFUR_STATUS_SUCCESS);
    sulfur_audio_analyser_configuration config = {
        .fft_size = 64U, .min_decibels = -100.0f, .max_decibels = -30.0f, .smoothing = 0.8f};
    for (unsigned failure = 1U; failure <= 4U; failure++) {
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_ALLOCATION_FAILED);
        calloc_failure_countdown = 0U;
    }
    assert_int_equal(sulfur_audio_node_set_analyser(analyser, &config), SULFUR_STATUS_SUCCESS);
    sulfur_audio_graph_destroy(graph);
    sulfur_audio_sound_destroy(sound);
#endif
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_graph_contract),
        cmocka_unit_test(test_sound_reaches_output),
        cmocka_unit_test(test_connection_rules),
        cmocka_unit_test(test_command_capacity),
        cmocka_unit_test(test_graph_as_sound),
        cmocka_unit_test(test_node_lifecycle),
        cmocka_unit_test(test_param_automation),
        cmocka_unit_test(test_param_connections),
        cmocka_unit_test(test_channel_mixing),
        cmocka_unit_test(test_speaker_up_mixing),
        cmocka_unit_test(test_gain),
        cmocka_unit_test(test_waveshaper),
        cmocka_unit_test(test_delay),
        cmocka_unit_test(test_feedback_delay),
        cmocka_unit_test(test_sine_oscillator),
        cmocka_unit_test(test_builtin_waveforms),
        cmocka_unit_test(test_periodic_wave),
        cmocka_unit_test(test_biquad_filters),
        cmocka_unit_test(test_compressor),
        cmocka_unit_test(test_convolution_matches_direct_sum),
        cmocka_unit_test(test_convolution_channels),
        cmocka_unit_test(test_convolution_normalize_and_errors),
        cmocka_unit_test(test_analyser_time_domain),
        cmocka_unit_test(test_analyser_frequency_domain),
        cmocka_unit_test(test_allocation_failure),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
